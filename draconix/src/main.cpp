// draconix: the dragon boss. The client side registers the 26 piece models, defines the body (rig and
// clips in data/), takes the console command and asks the server side over a channel; the server side spawns the game's Dragon
// creature, asleep, and tells the client its id; the client then attaches the body to it.
//
// Server side, every tick: the brain (brain.hpp) reads the players and the dragon's threat map and gives the order for the
// steering on the baked walk clips (move.hpp), the clip the body plays and the moments of the attacks; the hits are
// placed on the mod's own posed copy of the body (pose.hpp, attacks.hpp) and made through the game's hit path at the next World
// step. What the clients cannot see in the game's own creature updates goes to them on `draconix:state` (state.hpp).
// Client side, every frame: the clip the server side tells, the walk clip's rate from the speed seen, the look at the target
// (look.hpp), the attacks' effects at the clips' markers (fx.hpp) and the sounds at the clips' times (sound.hpp).
//
// gait.hpp, legs.cpp, spine.hpp and walk.hpp's ClientGait are a procedural gait that the game does not use.
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <span>
#include <sstream>
#include <string>
#include <vector>

#include "attacks.hpp"
#include "bar.hpp"
#include "brain.hpp"
#include "damage.hpp"
#include "creature_body_core.h"
#include "den/den.hpp"
#include "egg/egg.hpp"
#include "egg/place.hpp"
#include "fx.hpp"
#include "kyubu.hpp"
#include "egg/fight.hpp"
#include "egg/growth.hpp"
#include "egg/pet.hpp"
#include "egg/fly.hpp"
#include "egg/swim.hpp"
#include "egg/ride.hpp"
#include "egg/ride_camera.hpp"
#include "egg/ride_fly.hpp"
#include "egg/seat.hpp"
#include "files.hpp"
#include "look.hpp"
#include "move.hpp"
#include "music.hpp"
#include "path.hpp"
#include "pose.hpp"
#include "slam_circle.hpp"
#include "sound.hpp"
#include "state.hpp"
#include "steer.hpp"
#include "tuning.hpp"
#include "walk.hpp"

namespace {

namespace move = dragon::move;
namespace look = dragon::look;
namespace brain = dragon::brain;
namespace attacks = dragon::attacks;
namespace state = dragon::state;

constexpr const char* kSpawnChannel = "draconix:spawn";
constexpr const char* kSpawnedChannel = "draconix:spawned";
constexpr const char* kWalkChannel = "draconix:walk";
// A bite or slam on a joined player. On Server.exe the game only passes the hit on to the player's client (cube::World::applyHit
// returns early for a player without a local one), which takes the hit's damage and stun itself but never its direction. So the
// server side sends the knock here, and that client applies it as applyHit does.
constexpr const char* kStruckChannel = "draconix:struck";
struct StruckMsg {
    uint32_t magic = 0x4B525453;   // 'STRK'
    int32_t stun_ms = 0;           // the hit's stun, after the 3 s recovery gate (the packet carries it to the client too)
    int64_t target = 0;            // the player's creature id
    float knock[3] = {0, 0, 0};    // blocks a second
    char what[8] = {};
};
constexpr uint32_t kLookGroup = 2;                         // the body's offset group of the look-at

// Two things have no Kyubu call and read the World's creature map (World + 4): the pet's HUD head model (a write into the creature) and
// the `dragon ground` test command. The map is a std::map of the game's: a head node whose parent is the root; a node is left,
// parent, right, colour, isnil (+0x0D), then the key (+0x10) and the creature's pointer (+0x18).
constexpr uint32_t kWorldCreatures = 0x4;
constexpr uint32_t kRollMs = 600;          // a dodge roll's time left at its start
constexpr uint32_t kNodeLeft = 0x0, kNodeParent = 0x4, kNodeRight = 0x8, kNodeIsNil = 0xD, kNodeKey = 0x10, kNodeValue = 0x18;
constexpr uint32_t kMaxListed = 2048;      // the most creatures taken from one creature_list

int64_t floor_block(int64_t u) { return u >= 0 ? u / 65536 : -((-u + 65535) / 65536); }

uint32_t rd32(uintptr_t a) {
    uint32_t v;
    std::memcpy(&v, reinterpret_cast<void*>(a), 4);
    return v;
}
uint8_t rd8(uintptr_t a) { return *reinterpret_cast<uint8_t*>(a); }

// The node of such a map whose key is `key` (ids compare signed, as the game does), or 0.
uintptr_t find_node(uintptr_t map, int64_t key) {
    const uint32_t head = rd32(map);
    if (!head) return 0;
    uint32_t node = rd32(head + kNodeParent);
    for (int n = 0; node && !rd8(node + kNodeIsNil) && n < 64; ++n) {
        int64_t k;
        std::memcpy(&k, reinterpret_cast<void*>(uintptr_t(node) + kNodeKey), 8);
        if (key < k) node = rd32(node + kNodeLeft);
        else if (k < key) node = rd32(node + kNodeRight);
        else return node;
    }
    return 0;
}

std::string module_dir() {   // the mod folder (the DLL is in its bin/)
    HMODULE h = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&module_dir), &h);
    char p[MAX_PATH] = {};
    GetModuleFileNameA(h, p, MAX_PATH);
    std::string s = p;
    s = s.substr(0, s.find_last_of("\\/"));
    return s.substr(0, s.find_last_of("\\/"));
}

// ---- the den: the structure draconix:den (assets/structures/den.structure.toml), laid by den.hpp
constexpr const char* kDenId = "draconix:den";

// The plans of the last few dens: the generator and each zone's structure.built want the same one (zone thread and game thread).
// A thread that asks for a plan another thread is making waits for that one, so a den is never worked out twice at once.
static_assert(sizeof(dragon::den::ZoneCell) == sizeof(KyubuWorldgenCell) && offsetof(dragon::den::ZoneCell, block) == offsetof(KyubuWorldgenCell, block));
std::shared_ptr<const dragon::den::Plan> den_plan(int32_t x, int32_t y, int32_t z) {
    using PlanPtr = std::shared_ptr<const dragon::den::Plan>;
    struct Recent {
        std::array<int32_t, 3> at;
        std::shared_future<PlanPtr> plan;
    };
    static std::mutex mu;
    static std::vector<Recent> recent;
    const std::array<int32_t, 3> at{x, y, z};
    std::promise<PlanPtr> making;
    {
        std::unique_lock<std::mutex> lock(mu);
        for (const Recent& r : recent)
            if (r.at == at) {
                std::shared_future<PlanPtr> ready = r.plan;
                lock.unlock();
                return ready.get();
            }
        recent.insert(recent.begin(), Recent{at, making.get_future().share()});
        if (recent.size() > 4) recent.pop_back();
    }
    try {
        PlanPtr p = std::make_shared<const dragon::den::Plan>(dragon::den::make_plan(x, y, z));
        making.set_value(p);
        return p;
    } catch (...) {
        making.set_exception(std::current_exception());
        std::lock_guard<std::mutex> lock(mu);
        recent.erase(std::remove_if(recent.begin(), recent.end(), [&](const Recent& r) { return r.at == at; }), recent.end());
        throw;
    }
}

// The structure's generator: the piece (one block under the hood's floor, closed by its cap), then the plan's fills. `user` is the API
// table.
void KYUBU_CALL den_generator(KyubuModHandle self, KyubuStructureBuilder* b, void* user) {
    const KyubuApi* api = static_cast<const KyubuApi*>(user);
    KyubuStructureAttempt at = {};
    at.size = sizeof at;
    if (api->structure_builder_attempt(self, b, &at) != KY_OK) return;
    const auto p = den_plan(at.anchor[0], at.anchor[1], at.anchor[2]);
    if (p->refused) {   // near a zone's edge: no turn keeps the hood in one zone (den.hpp hood_turn)
        api->structure_builder_fail(self, b, "the anchor lies too near a zone's edge for the den's hood");
        return;
    }
    int32_t mouth = -1, base = -1, placed = -1;
    if (api->structure_builder_piece(self, b, "mouth", &mouth) != KY_OK ||
        api->structure_builder_connector(self, b, uint32_t(mouth), "base", &base) != KY_OK ||
        api->structure_builder_place(self, b, uint32_t(mouth), p->mouth_pos[0], p->mouth_pos[1], p->mouth_pos[2], p->rot, &placed) != KY_OK ||
        api->structure_builder_cap(self, b, uint32_t(placed), uint32_t(base), nullptr) != KY_OK) {
        api->structure_builder_fail(self, b, "the den's piece 'mouth' (connector 'base') or its cap is missing");
        return;
    }
    for (const dragon::den::Fill& f : p->fills) {
        const KyubuBlock block = {{f.color.r, f.color.g, f.color.b}, f.type};
        api->structure_builder_fill(self, b, f.min[0], f.min[1], f.min[2], f.max[0], f.max[1], f.max[2], &block);
    }
}

using dragon::walk::kClipCount;
using dragon::walk::kClips;
using dragon::walk::kStandLift;
using dragon::walk::rig_models;
using dragon::walk::slurp;

// The seat: the game's draw of a rider asks rider_offset(out, race) for a correction to the seat (0x413CA8, the only caller; its z adds to the
// height mount box x 0.75). It is zero for the Dragon, which would put the rider on top of the wings. The hook lowers it by g_ride_drop blocks,
// which ride_frame keeps for the pet being ridden. The draw thread reads it, the frame thread writes it: one float.
struct RideVec3 { float x, y, z; };
using RideOffsetFn = RideVec3*(*)(RideVec3*, int32_t);
RideOffsetFn g_rider_offset_next = nullptr;
volatile float g_ride_drop = 0.0f;
volatile float g_ride_seat[3] = {0.0f, 0.0f, 0.0f};   // how far the clip has moved the seat from its place at rest (ride_seat_follow), on the rider's axes

RideVec3* rider_offset_hook(RideVec3* out, int32_t race) {
    RideVec3* r = g_rider_offset_next ? g_rider_offset_next(out, race) : out;
    if (r && race == int32_t(dragon::kEntityTypeDragon)) {
        r->x += g_ride_seat[0];
        r->y += g_ride_seat[1];
        r->z += g_ride_seat[2] - g_ride_drop;
    }
    return r;
}

void ride_seat_set(float x, float y, float z) {
    g_ride_seat[0] = x;
    g_ride_seat[1] = y;
    g_ride_seat[2] = z;
}

// The ridden dragon makes no game footsteps: they do not match its gait. During a ride the game moves the rider and pins the pet under them, so the World
// queues the step and the landing thud for the rider. The game controller plays the queue later, so the two queue sites tag such a sound with a pitch no
// game sound has and the play site gives a tagged sound volume 0. g_ridden_pet and g_dragon_rider are the low 32 bits of the two ids while the local player
// rides a Dragon pet (0: no ride); each is one aligned word, written by ride_frame.
volatile uint32_t g_ridden_pet = 0;
volatile uint32_t g_dragon_rider = 0;
constexpr float kMutedPitch = -1.0f;
constexpr uintptr_t kCreatureIdAt = 0x8, kSoundPitchAt = 0x10, kSoundVolumeAt = 0x14;
constexpr uintptr_t kStepSoundAt = 0xF8, kLandSoundAt = 0x470, kLandCreatureAt = 0x2B14;   // below EBP in cube::World::update

void tag_ridden_sound(uintptr_t creature, uintptr_t sound) {
    const uint32_t ridden = g_ridden_pet, rider = g_dragon_rider;
    if (!ridden || !rider || !creature) return;
    uint32_t id = 0;
    std::memcpy(&id, reinterpret_cast<void*>(creature + kCreatureIdAt), 4);
    if (id == ridden || id == rider) std::memcpy(reinterpret_cast<void*>(sound + kSoundPitchAt), &kMutedPitch, 4);
}

void KYUBU_CALL pet_step_sound_site(KyubuCpuContext* ctx, void*) { tag_ridden_sound(ctx->edi, uintptr_t(ctx->ebp) - kStepSoundAt); }

void KYUBU_CALL pet_land_sound_site(KyubuCpuContext* ctx, void*) {
    uint32_t creature = 0;
    std::memcpy(&creature, reinterpret_cast<void*>(uintptr_t(ctx->ebp) - kLandCreatureAt), 4);
    tag_ridden_sound(creature, uintptr_t(ctx->ebp) - kLandSoundAt);
}

void KYUBU_CALL queued_sound_play_site(KyubuCpuContext* ctx, void*) {
    const uintptr_t sound = ctx->esi;
    float pitch = 0.0f;
    std::memcpy(&pitch, reinterpret_cast<void*>(sound + kSoundPitchAt), 4);
    if (pitch != kMutedPitch) return;
    const float silent = 0.0f, normal = 1.0f;
    std::memcpy(reinterpret_cast<void*>(sound + kSoundVolumeAt), &silent, 4);
    std::memcpy(reinterpret_cast<void*>(sound + kSoundPitchAt), &normal, 4);
}

struct Draconix {
    kyubu::Mod& m;
    dragon::Tuning tuning;
    attacks::Tuning hits;
    brain::Params brain_params;         // the red dragon's (a walker takes a copy)
    std::string dir;
    dragon::Files files;                // the mod's own files: its package first (a zip's data is not on disk), then `dir`
    dragon::pose::Poser poser;          // the mod's own posed copy of the body, both sides
    bool posed = false;
    float head_rest[3] = {0, 60, 40};   // the head's place in the idle, voxels from the rig's origin
    float mouth_ahead = 5.0f;           // blocks from the body's centre to the mouth while the fire is on
    look::Params look_params;

    // ---- client
    // The bodies: 0 and 1 the boss's (red, black: by dragon::Variant), 2 and 3 the pet's (the half-size dragon, data/pet.rig.toml:
    // the boss's rig with pieces of half the voxels drawn twice as large). The pet's clips, gait and scale are the boss's.
    // Body 4 is the red boss's: the same pieces in a darker red (db-dark-*.cub). Body 0 keeps the bright red, which the
    // companion's full-detail body wears.
    static constexpr int kBodies = 5;
    static constexpr int kPetBody = 2;
    static constexpr int kDarkBody = 4;
    static uint8_t boss_body(uint8_t variant) { return variant ? variant : uint8_t(kDarkBody); }
    KyubuBody body[kBodies] = {0, 0, 0, 0, 0};
    bool defined[kBodies] = {false, false, false, false, false};
    std::vector<uint32_t> body_slots[kBodies];   // the model slots each body was defined with: a world's id map can renumber them
    std::string pet_rig_text;                    // data/pet.rig.toml; empty: the pet wears the boss's body
    uint8_t pet_body(uint8_t variant) const { return pet_rig_text.empty() ? variant : uint8_t(kPetBody + variant); }
    // The body a pet of this level wears: the half-detail pet body, and from level 80 the boss's own body (the same rig, joints and clips; the
    // scale is the pet's, so it is the same size with twice the voxels).
    uint8_t pet_body_at(uint8_t variant, int level) const { return dragon::pet::detailed(level) ? variant : pet_body(variant); }
    const std::string& rig_of_body(int b) const { return b >= kPetBody && b < kDarkBody && !pet_rig_text.empty() ? pet_rig_text : poser.rig_text; }
    struct Pending {
        int64_t id;
        uint8_t variant;
        int frames = 0;
        float full_hp = 0;   // the server side's word for its full hp (0: not told)
    };
    static constexpr int kPendingFrames = 1800;   // about 30 s; a den's dragon still near is announced again
    std::vector<Pending> pending;   // dragons the server spawned, not yet seen in this side's World
    std::unique_ptr<dragon::fx::Fx> fx;

    // a dragon wearing the body: what the server side last told, the speed the game shows, the look-at.
    struct ClientDragon {
        int64_t id = 0;
        uint8_t variant = 0;            // dragon::Variant
        state::StateMsg st = {};
        bool has_state = false;
        uint32_t seen_seq = 0xFFFFFFFFu;
        bool seen = false;
        bool name_logged = false;
        float name_wait_s = 0;
        double px = 0, py = 0;          // last frame's place, blocks
        float vx = 0, vy = 0;           // blocks a second, smoothed
        look::State look;
        look::Offsets offsets = {};
        double carry[dragon::fxmath::kMaxEmitters] = {};
        dragon::fx::Fx::Roar roar;      // the wake-up roar's rings and beams
        float roar_prev_ms = -1.0f;
        bool mark_shown = false;
        int inv_tried = -1;             // the invulnerable bit last asked of this side's copy (0 or 1; -1 none yet)
        unsigned frames = 0;
        std::string snd_clip;           // the clip of last frame and its time then: the sounds between the two times are played
        float snd_ms = 0;
        float hp = 0, hp_most = 0;      // last frame's hp and the most seen (its full hp), for the groan
        float full_hp = 0;              // the server side's word for its full hp (the announcement): a copy made again mid-fight keeps it
        float groan_wait = 0;
        uint32_t bar = 0;               // its health bar in BossBar (0 for none)
        uint32_t bites_heard = 0;       // the server side's landed-bite count the chomp was played for
        bool bites_known = false;       // false until a state has set bites_heard (a dragon joined late does not chomp for old bites)
    };
    std::vector<ClientDragon> dragons;
    std::array<double, 3> gone_at = {0, 0, 0};   // the last place, in blocks, of the last dragon to leave `dragons` ([2] is 1 once set)
    dragon::bar::DragonBar health_bar{m};   // the bar through the optional BossBar mod (bar.hpp)
    dragon::music::MusicOut music_out;   // the fight's music (music.hpp): not a sound of the world, the same volume anywhere in the fight
    dragon::music::Fader music_fade;
    bool music_want = false;             // this frame: some dragon calls for it at the local player
    std::vector<state::StateMsg> told;  // states told for dragons not wearing the body yet

    // ---- server: every dragon the mod spawned. reply_to is the connection to tell the id to once the creature is in the map (the
    // step after creature_spawn), -1 when told.
    struct Walker {
        KyubuCreature h = 0;
        int64_t reply_to = -1;
        uint8_t variant = 0;
        dragon::walk::ServerWalk walk;   // origin (the dragon's home), place and state (walk.hpp)
        move::Mover mover;               // the baked gaits' steering (move.hpp)
        brain::Brain brain;
        brain::Params params;
        look::State look;
        float spawn_hp = 0;              // its full hp (the game's times hp_mul)
        float damage_stat = 0;           // damage.hpp, by its level: the attacks' damage is multiples of this
        float hp_mul = dragon::kRedHpMultiplier;
        float damage_mul = 1.0f;
        float face_turn = 0;             // degrees a second: the turn of an attack's wind-up (move::face_step)
        double asleep_log = 0;           // seconds to the next "asleep" line (who it sees while it sleeps)
        brain::Attack logged_attack = brain::Attack::None;
        unsigned attack_n[4] = {0, 0, 0, 0};   // how many of each attack it has started (the log's serial numbers)
        uint32_t bites = 0;              // the bites that have landed on a player (state.hpp: the clients' chomp)
        uint32_t bite_counted = 0;       // the serial (attack_n[1]) of the last bite counted in bites
        uint32_t flags = 0;              // the creature flags last set
        bool blocked = false;
        double land_z = 0;               // the ground at the leap's landing spot, blocks
        double heal_wait = 0;
        double place_wait = 0;           // seconds waited for the ground under a fresh spawn
        state::StateMsg told = {};       // the last state told to every client (each one draws the same dragon)
        bool told_any = false;
        double since_told = 0;           // seconds
        brain::State logged_state = brain::State::Sleeping;
        int den = -1;                    // its entry in den_dragons, -1 for a dragon made by command
        double announce = 0;             // seconds to the next telling of every client (a late joiner hears of it too)
        bool room = false;               // it lies in a den's room: the room bounds its fight (brain Params::room)
        double room_wx = 0, room_wy = 0; // the room's centre, world blocks (params.room_cx, room_cy follow the walk's origin)
        double room_z0 = 0, room_z1 = 0; // its height band (den.hpp room_band): a player over the roof or under the floor is out of the room
        float last_hp = 1.0f;            // last seen: whether it was killed or despawned when it goes
        int64_t last_pos[3] = {0, 0, 0};
        int64_t game_id = 0;             // last seen
        dragon::slam_circle::Set circles;   // the black dragon's slams leave them (slam_circle.hpp)
    };
    std::vector<Walker> walkers;
    struct PlayerInfo {
        int64_t id = 0;
        KyubuCreature h = 0;
        int64_t pos[3] = {0, 0, 0};
        float hp = 0;
        bool pet = false;
    };
    std::vector<int64_t> player_ids, pet_ids;
    std::vector<dragon::egg::Owned> pet_owner;   // (player, pet) as the players' pet_id names them (a pet's hit is its owner's)
    std::vector<PlayerInfo> players;
    size_t pets_logged = 0;
    std::vector<PlayerInfo> pets;   // the players' pets (hostile type 5, named by a player's pet_id): targets of the dragon's attacks
    double players_wait = 0;
    int players_refused = 0;   // ids of the creature map's players that the API did not give as a living player (for the log)
    struct PendingHit {
        KyubuCreature attacker = 0;
        int64_t target = 0;
        KyubuHit hit = {};
        const char* what = "";
        unsigned n = 0;   // the attack's serial number, for the log
        uint32_t bite = 0;   // a bite's serial (its attacker's attack_n[1]), 0 for the other hits: a landed one counts once
    };
    std::vector<PendingHit> pending_hits;
    std::vector<std::array<int32_t, 3>> den_listed;   // the anchors of the last `den list`, in its order (`den visit`)
    // `dragon walk`, `dragon back` and `dragon stop`, for testing: while `manual` the brain is off and every dragon obeys
    bool manual = false;
    enum class Drive { None, Goto, Back } drive = Drive::None;
    move::Gait drive_gait = move::Gait::Walk;
    double goal[2] = {0, 0};
    float back_left = 0;                 // blocks still to back off
    float hurt_share = 0;                // `dragon hurt`: the share of its full hp each awake dragon loses at the next tick
    unsigned log_tick = 0, wait_log = 0;
    bool tick_seen = false;
    dragon::pet::FightParams fight_params;   // the boss's reaches and clip times at the smallest pet's scale (load_pose; a pet has its own at its size, fight_params_at)
    dragon::pet::Clips fight_clips;
    uintptr_t ctrl_addr = 0;
    dragon::SteerParams steer;
    bool dedicated = false;      // Server.exe: every player is remote (kStruckChannel)
    std::mutex struck_mu;
    std::vector<StruckMsg> struck;
    float watched_hp = -1.0f;    // the local player's hp last frame, while dragons are near (the hp line)

    bool host_mode_is(KyubuHostMode mode) const {
        KyubuHostInfo hi = {};
        hi.size = sizeof hi;
        return m.api()->host_info(&hi) == KY_OK && hi.mode == mode;
    }

    static std::string id_of(const std::string& file) { return "draconix:" + file.substr(0, file.size() - 4); }

    // The test commands and the server requests behind them work only with the option dev_commands on. Each side reads its
    // own: a server without it ignores what a joined client asks for.
    static constexpr const char* kDevCommandsOff =
        "draconix: refused: the option dev_commands is off (set it to true in kyubu/config/draconix.toml, on the server too)";
    bool dev_commands() const { return m.config_bool("dev_commands", false); }

    explicit Draconix(kyubu::Mod& mod) : m(mod), dir(module_dir()) {
        files.api = m.api();
        files.self = m.handle();
        files.dir = dir;
        load_pose();
        {   // the pet's rig, lowered like the boss's (pose.hpp): the creature stands kStandLift over the ground and the body is drawn that much lower
            bool lowered = false;
            pet_rig_text = dragon::walk::lowered_rig(files.text("data/pet.rig.toml"), float(dragon::walk::kStandLift / double(dragon::kBossScale)), lowered);
            if (!lowered) pet_rig_text.clear();   // no rig, or one without the "ground" node: the pet wears the boss's body
        }
        ctrl_addr = m.symbol("cube::game_controller");
        den_init();
        if (m.side() == KY_SIDE_SERVER) {
            dedicated = host_mode_is(KY_MODE_DEDICATED);
            m.api()->channel_register(m.handle(), kSpawnChannel, KY_SIDE_SERVER, &Draconix::on_spawn_request, this);
            m.api()->channel_register(m.handle(), kWalkChannel, KY_SIDE_SERVER, &Draconix::on_walk_request, this);
            m.api()->channel_register(m.handle(), dragon::egg::kPlaceChannel, KY_SIDE_SERVER, &Draconix::on_egg_place, this);
            m.api()->channel_register(m.handle(), dragon::pet::kRideChannel, KY_SIDE_SERVER, &Draconix::on_ride_clip, this);
            steer.body_length = tuning.scale * 190.0f;
            steer.leg_height = 0.25f * steer.body_length;
            m.on("sim.tick", [this](KyubuEvent& e) { tick(e); });
            m.on("sim.world_step", [this](KyubuEvent&) { world_step(); });
            m.on("lifecycle.world_exit", [this](KyubuEvent&) { natural_world_exit(); });
            m.on("creature.pet_built", [this](KyubuEvent& e) { pet_built(e); });
            m.info("draconix: server side ready");
            return;
        }
        m.on("lifecycle.register", [this](KyubuEvent&) { register_models(); });
        m.on("asset.models_loaded", [this](KyubuEvent&) { find_pile_models(); });
        m.on("lifecycle.world_exit", [this](KyubuEvent&) {
            coins_clear();
            egg_world_exit();
            circles_clear();
        });
        // the draw callback can be registered only while a world is loaded; the world's id map may renumber the models, so the slots are read again
        m.on("lifecycle.world_enter", [this](KyubuEvent&) {
            player_logged = false;
            find_pile_models();
            // world_enter comes from another thread: the game calls need the game thread
            m.api()->run_on_main_thread(m.handle(), &Draconix::prepare_bodies_task, this);
            if (draw_registered) return;
            m.api()->run_on_main_thread(m.handle(), &Draconix::register_draw_task, this);
        });
        m.on("registry.remapped", [this](KyubuEvent&) { find_pile_models(); });
        m.api()->channel_register(m.handle(), kSpawnedChannel, KY_SIDE_CLIENT, &Draconix::on_spawned, this);
        m.api()->channel_register(m.handle(), state::kChannel, KY_SIDE_CLIENT, &Draconix::on_state, this);
        m.api()->channel_register(m.handle(), dragon::slam_circle::kChannel, KY_SIDE_CLIENT, &Draconix::on_circles, this);
        m.api()->channel_register(m.handle(), dragon::egg::kStateChannel, KY_SIDE_CLIENT, &Draconix::on_egg_state, this);
        m.api()->channel_register(m.handle(), dragon::egg::kHatchChannel, KY_SIDE_CLIENT, &Draconix::on_egg_hatch, this);
        m.api()->channel_register(m.handle(), dragon::pet::kChannel, KY_SIDE_CLIENT, &Draconix::on_pet_state, this);
        m.api()->channel_register(m.handle(), kStruckChannel, KY_SIDE_CLIENT, &Draconix::on_struck, this);
        {   // The local player may ride a Dragon pet of level 50 or more (the game's Pet Riding skill is still needed), and R gets off
            const KyubuResult rr = m.pet_ride_rule(int32_t(dragon::kEntityTypeDragon), &Draconix::on_ride_rule, this);
            m.info("draconix: ride rule for the Dragon pet (from level %d) -> %d", tuning.ride_level, int(rr));
            m.on("input.key", [this](KyubuEvent& e) { ride_key(e); });
            m.on("window.focus", [this](KyubuEvent& e) {
                if (e.data && e.data_size >= sizeof(KyubuWindowFocusData) && !static_cast<const KyubuWindowFocusData*>(e.data)->active)
                    space_held = shift_held = false;
            });
            KyubuId seat_id = 0;
            const KyubuResult sr = m.api()->hook_symbol(m.handle(), "rider_offset", reinterpret_cast<void*>(&rider_offset_hook), 0,
                                                        reinterpret_cast<void**>(&g_rider_offset_next), &seat_id);
            m.info("draconix: rider seat hook (rider_offset) -> %d", int(sr));
            // The flight's step, after the game's speed cap and before its gravity, on every path
            const uintptr_t fly_at = m.symbol("cube::World::gravityStartSite");
            KyubuId fly_id = 0;
            const KyubuResult fr = fly_at ? m.api()->hook_mid(m.handle(), fly_at, &Draconix::ride_fly_site, this, &fly_id) : KY_E_NOT_FOUND;
            m.info("draconix: ridden flight hook (gravityStartSite) -> %d", int(fr));
            m.on("sim.world_step", [this](KyubuEvent&) { ride_fly_world_step(); });
            // The muted sites: a footstep and a landing as they are queued, and a queued sound as it is played. Each must still hold its
            // expected instruction.
            static const uint8_t kPitchLoad[] = {0xF3, 0x0F, 0x10, 0x46, 0x10}, kQueueLoad[] = {0x8B, 0x8D, 0xD8, 0xD4, 0xFF, 0xFF};
            const struct { const char* name; KyubuMidHookFn fn; const uint8_t* bytes; size_t len; } mute_sites[] = {
                {"cube::World::walkStepSoundSite", &pet_step_sound_site, kQueueLoad, sizeof kQueueLoad},
                {"cube::World::landingSoundSite", &pet_land_sound_site, kQueueLoad, sizeof kQueueLoad},
                {"cube::GameController::queuedSoundPlaySite", &queued_sound_play_site, kPitchLoad, sizeof kPitchLoad},
            };
            const auto site = [this](const char* name, const uint8_t* bytes, size_t len) -> uintptr_t {
                const uintptr_t at = m.symbol(name);
                return at && std::memcmp(reinterpret_cast<void*>(at), bytes, len) == 0 ? at : 0;
            };
            bool sites_ok = true;
            for (const auto& s : mute_sites) sites_ok = sites_ok && site(s.name, s.bytes, s.len) != 0;
            if (!sites_ok) m.warn("draconix: ridden step mute off: the game's code is not the expected build");
            else for (const auto& s : mute_sites) {
                KyubuId id = 0;
                const KyubuResult hr = m.api()->hook_mid(m.handle(), m.symbol(s.name), s.fn, nullptr, &id);
                m.info("draconix: ridden step mute (%s) -> %d", s.name, int(hr));
            }
            // The camera of a ridden flight: both sites hand the game's blend another target, so its easing and its collision with blocks still apply.
            static const uint8_t kFocusBlend[] = {0x50, 0x6A, 0x02, 0x8D, 0x8F, 0x58, 0x01, 0x00, 0x00}, kZoomBlend[] = {0x8D, 0x8F, 0xBC, 0x01, 0x00, 0x00};
            const struct { const char* name; const char* symbol; KyubuMidHookFn fn; const uint8_t* bytes; size_t len; } camera_sites[] = {
                {"focus height", "cube::GameController::cameraFocusBlendSite", &Draconix::ride_camera_focus_site, kFocusBlend, sizeof kFocusBlend},
                {"distance", "cube::GameController::cameraZoomBlendSite", &Draconix::ride_camera_zoom_site, kZoomBlend, sizeof kZoomBlend},
            };
            bool camera_ok = true;
            for (const auto& s : camera_sites) camera_ok = camera_ok && site(s.symbol, s.bytes, s.len) != 0;
            if (!camera_ok) m.warn("draconix: flight camera off: the game's code is not the expected build");
            else for (const auto& s : camera_sites) {
                KyubuId id = 0;
                const KyubuResult hr = m.api()->hook_mid(m.handle(), m.symbol(s.symbol), s.fn, this, &id);
                m.info("draconix: flight camera (%s) -> %d", s.name, int(hr));
            }
            // The game tilts a creature in water forward; the site must still hold the instruction that sets the tilt's -60 degrees.
            client_pets.reserve(32);   // the hook below reads it: it never moves
            static const uint8_t kWaterTilt[] = {0xC7, 0x85, 0x0C, 0xD3, 0xFF, 0xFF, 0x00, 0x00, 0x70, 0xC2};
            const uintptr_t tilt_at = site("cube::World::waterTiltSite", kWaterTilt, sizeof kWaterTilt);
            if (!tilt_at) {
                m.warn("draconix: level rider in water off: the game's code is not the expected build");
            } else {
                KyubuId id = 0;
                const KyubuResult hr = m.api()->hook_mid(m.handle(), tilt_at, &Draconix::ride_water_tilt_site, this, &id);
                m.info("draconix: level rider in water -> %d", int(hr));
            }
        }
        m.api()->register_command(m.handle(), "draconix:dragon",
                                  "dragon spawn [red|black] [level] [wake <n>] | walk|gallop <dx> <dy> | back [blocks] | stop | brain on|off | only bite|flame|leap|all | hurt [percent] | egg [chance] | egg give [red|black] | egg use [red|black] | tp <dx> <dy> | tp to <blocks> | ground <label> <count> | pets [label]",
                                  &Draconix::on_command, this);
        m.api()->register_command(m.handle(), kDenId, "den [list] | go | dragon [red|black] [level] | visit <n> [room]: the dens near you",
                                  &Draconix::on_den_command, this);
        if (posed) fx = std::make_unique<dragon::fx::Fx>(m, poser);
        if (fx) fx->slam_scale = hits.slam_radius / 8.0f;   // the preview's ring was made for a slam of 8 blocks
        {   // the track is in the package (a zip's assets are not on disk)
            const std::string theme = files.text("assets/music/boss_theme.ogg");
            if (theme.empty()) m.warn("draconix: no boss music (assets/music/boss_theme.ogg was not read)");
            else if (music_out.open_memory(theme.data(), theme.size(), "assets/music/boss_theme.ogg")) m.info("draconix: boss music loaded");
            else m.warn("draconix: no boss music (%s)", music_out.why().c_str());
        }
        m.on("frame.begin", [this](KyubuEvent& e) {
            player_seen_frame();
            struck_frame();
            bodies_frame();
            attach_pending();
            body_frame(e);
            circles_frame(float(frame_dt(e)));
            egg_frame(frame_dt(e));
            pet_frame(frame_dt(e));
            ride_frame(frame_dt(e));
            ride_camera_frame(frame_dt(e));
            music_frame(e);
            den_lights_frame();
            den_metal_frame();
        });
        m.info("draconix: client side ready, mod dir %s, scale %.3f", dir.c_str(), tuning.scale);
    }

    // Once per world, a log line where the local player first stands. A joined client enters its world before the server has placed
    // the player (its z still 0), so the line waits for a z.
    bool player_logged = false;
    void player_seen_frame() {
        if (player_logged) return;
        KyubuCreature p = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(p) != KY_OK || m.creature_get(p, info) != KY_OK || info.pos[2] == 0) return;
        player_logged = true;
        m.info("draconix: player in the world at %.1f %.1f %.1f", info.pos[0] / 65536.0, info.pos[1] / 65536.0, info.pos[2] / 65536.0);
    }

    static void KYUBU_CALL on_struck(uint32_t, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        StruckMsg s;
        if (len < sizeof s) return;
        std::memcpy(&s, data, sizeof s);
        if (s.magic != StruckMsg().magic) return;
        s.what[sizeof s.what - 1] = 0;
        std::lock_guard<std::mutex> lock(self->struck_mu);
        if (self->struck.size() < 64) self->struck.push_back(s);
    }

    // A joined client: the knock of the server's bites and slams on the local player, as cube::World::applyHit gives it to a player in
    // single-player (a tenth of it on a stunned player when the hit has no stun; kept only when it outdoes the knock there; a stunning
    // hit stops the walk). The hit's damage and stun come in the game's own packet. While a dragon is near, a drop of the player's hp is
    // logged with its stun.
    void struck_frame() {
        std::vector<StruckMsg> got;
        {
            std::lock_guard<std::mutex> lock(struck_mu);
            got.swap(struck);
        }
        KyubuCreature p = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(p) != KY_OK || m.creature_get(p, info) != KY_OK) {
            watched_hp = -1.0f;
            return;
        }
        KyubuCreatureState st = {};
        st.size = sizeof st;
        const bool have_state = m.creature_state_get(p, &st) == KY_OK;
        if (!dragons.empty() && watched_hp >= 0.0f && info.hp < watched_hp - 0.05f)
            m.info("draconix: player hp %.1f -> %.1f, stun %d ms", double(watched_hp), double(info.hp), have_state ? st.stun_ms : 0);
        watched_hp = dragons.empty() ? -1.0f : info.hp;
        for (const StruckMsg& s : got) {
            if (s.target != info.id || !have_state || !host_mode_is(KY_MODE_REMOTE_CLIENT)) continue;
            float push[3] = {s.knock[0], s.knock[1], s.knock[2]};
            if (st.stun_ms > 0 && s.stun_ms <= 0)
                for (float& v : push) v *= 0.1f;
            KyubuCreatureState w = {};
            w.size = sizeof w;
            if (push[0] * push[0] + push[1] * push[1] + push[2] * push[2] >= st.knock[0] * st.knock[0] + st.knock[1] * st.knock[1] + st.knock[2] * st.knock[2]) {
                w.fields |= KY_STATE_KNOCK;
                for (int i = 0; i < 3; ++i) w.knock[i] = push[i];
            }
            if (s.stun_ms > 0) w.fields |= KY_STATE_VELOCITY;   // velocity stays 0
            const KyubuResult r = w.fields ? m.api()->creature_state_set(m.handle(), p, &w) : KY_OK;
            m.info("draconix: struck by a dragon's %s: knock %.1f %.1f %.1f, stun %d (the player's %d ms) -> %d", s.what, double(push[0]), double(push[1]),
                   double(push[2]), s.stun_ms, st.stun_ms, int(r));
        }
    }

    // The mod's own copy of the body, and what the brain takes from the clips: their lengths, the leap's markers, and how far ahead
    // of the body the jaws snap in the bite.
    void load_pose() {
        posed = poser.load(files, tuning.scale);
        if (!posed) {
            m.error("draconix: the body cannot be posed (%s): no dragon, den dragon or egg is made, no attack hits", poser.error.c_str());
            return;
        }
        if (!poser.has_fx) m.warn("draconix: data/dragon.fx.toml was not read (%s): no effects", poser.error.c_str());
        if (!poser.lowered) m.warn("draconix: the rig's ground node was not found: the body is drawn %.2f blocks high", kStandLift);
        brain::Params& p = brain_params;
        p.wake_radius = tuning.wake_radius;
        p.leash = tuning.leash;
        p.far_limit = tuning.leash + 25.0f;
        p.sleep_up_ms = poser.duration_ms("sleep_up");
        p.sleep_down_ms = poser.duration_ms("sleep_down");
        p.bite_ms = poser.duration_ms("bite");
        p.flame_ms = poser.duration_ms("flame");
        p.leap_jump_ms = poser.duration_ms("leap_jump");
        p.leap_land_ms = poser.duration_ms("leap_land");
        const float climb = poser.marker_ms("leap_jump", "climb"), vanish = poser.marker_ms("leap_jump", "vanish");
        const float strike = poser.marker_ms("leap_land", "strike"), slam = poser.marker_ms("leap_land", "slam");
        if (climb >= 0) p.leap_climb_ms = climb;
        if (vanish >= 0) p.leap_vanish_ms = vanish;
        if (strike >= 0) p.leap_strike_ms = strike;
        if (slam >= 0) p.leap_slam_ms = slam;
        const kanimator::Solved idle = poser.solve("idle", 0.0f, true, nullptr, 0.0f);
        float at[3];
        if (poser.piece_centre(idle, "head_m", 0.0f, at))
            for (int i = 0; i < 3; ++i) head_rest[i] = at[i] / tuning.scale;
        else
            m.warn("draconix: the head was not measured: the look-at aims from a guess");
        const kanimator::Solved snap = poser.solve("bite", p.bite_hit_ms, false, nullptr, 0.0f);
        if (poser.piece_centre(snap, "jaw_m", 0.0f, at)) p.bite_reach = at[1];
        // the fire starts for a target it reaches: from the back of its close zone to most of the cone's length past the
        // mouth (the cone points down at the ground, so its reach along the ground is shorter than its length)
        const int fe = poser.has_fx ? poser.emitter("flame_core") : -1;
        if (fe >= 0) {
            const kanimator::Solved fs = poser.solve("flame", p.flame_on_ms + 200.0f, false, nullptr, 0.0f);
            float mouth[3];
            poser.point(poser.frame(fs, poser.fx.emitters[size_t(fe)].parent, poser.fx.emitters[size_t(fe)].steps).t, 0.0f, mouth);
            mouth_ahead = mouth[1];
            p.flame_min = std::fmax(0.0f, mouth_ahead - hits.flame_back);
            p.flame_max = mouth_ahead + 0.75f * hits.flame_length;
            p.keep_min = mouth_ahead + 5.0f;
            p.keep_max = p.flame_max - 3.0f;
        }
        m.info("draconix: leash %.0f far limit %.0f; mouth %.2f blocks ahead in the flame: fire for a target %.1f to %.1f blocks off, it keeps %.1f to %.1f",
               p.leash, p.far_limit, mouth_ahead, p.flame_min, p.flame_max, p.keep_min, p.keep_max);
        m.info("draconix: head at %.1f %.1f %.1f voxels in the idle; bite reach %.2f blocks; flame on %.0f to %.0f ms; leap climb %.0f vanish %.0f strike %.0f slam %.0f ms",
               head_rest[0], head_rest[1], head_rest[2], p.bite_reach, p.flame_on_ms, p.flame_off_ms, p.leap_climb_ms, p.leap_vanish_ms,
               p.leap_strike_ms, p.leap_slam_ms);
        {   // The pet fights with the boss's clips, so its reaches are the boss's times the body's ratio
            fight_params = fight_params_at(tuning.pet_scale);
            const dragon::pet::FightParams& f = fight_params;
            fight_clips.bite_ms = p.bite_ms;
            fight_clips.bite_hit_ms = p.bite_hit_ms;
            fight_clips.flame_ms = p.flame_ms;
            fight_clips.flame_on_ms = p.flame_on_ms;
            fight_clips.flame_off_ms = p.flame_off_ms;
            fight_clips.flame_tick_s = p.flame_tick_s;
            m.info("draconix: pet fight: bite reach %.2f +%.2f blocks at rate %.2f, flame %.2f to %.2f blocks from level %d, cooldowns bite %.1f s flame %.1f s, range %.0f",
                   double(f.bite_reach), double(f.bite_slack), double(f.bite_rate), double(f.flame_min), double(f.flame_max), f.flame_level, double(f.bite_cd_s), double(f.flame_cd_s),
                   double(f.range));
        }
    }

    // The pet's fight numbers at a body of `scale` blocks a voxel: the boss's reaches times the body's ratio, the bite's slack and
    // rate from the size (fight.hpp). Needs load_pose's brain_params.
    dragon::pet::FightParams fight_params_at(float scale) const {
        const brain::Params& p = brain_params;
        const float k = dragon::body_ratio(scale);
        dragon::pet::FightParams f;
        f.bite_reach = p.bite_reach * k;
        f.bite_slack = dragon::pet::bite_slack_at(dragon::pet::bite_hit_radius(hits.at_scale(scale).bite_radius, scale));
        f.bite_rate = dragon::pet::bite_rate_at(scale);
        f.flame_min = p.flame_min * k;
        f.flame_max = p.flame_max * k;
        return f;
    }

    // The look-at, run alike on both sides: the spring toward `target` (world units; null: none) for a body at `pos` facing
    // `yaw` in the clip `clip` at `clip_ms`. The server side poses the attacks' volumes with it, the client side draws it.
    //
    // In the flame clip the look aims the fire, not the eyes (pose.hpp's flame_aim). The spring's lag is what lets a player run out
    // of the fire.
    // `body_scale` is the body's blocks a voxel (0: the boss's; the pet's body is smaller).
    look::Offsets look_step(look::State& ls, const int64_t pos[3], float body_yaw, const char* clip, float clip_ms, const int64_t* target, float dt,
                            float body_scale = 0.0f) const {
        const double sc = body_scale > 0.0f ? double(body_scale) : double(tuning.scale);
        const float ratio = dragon::body_ratio(float(sc));
        const double r = double(body_yaw) * 0.017453292519943295, cs = std::cos(r), sn = std::sin(r);
        float yaw = 0.0f, pitch = 0.0f;
        bool has = false;
        float rel[3] = {0, 0, 0}, flat = 0.0f;
        if (target)
            for (int i = 0; i < 3; ++i) rel[i] = float(double(target[i] - pos[i]) / 65536.0);
        if (posed && target && std::strcmp(clip, "flame") == 0 &&
            poser.flame_aim(clip_ms, body_yaw, rel, 0.85f * hits.flame_length * ratio, look_params, yaw, pitch, &flat, body_scale)) {
            has = flat < look_params.range;
        } else if (target) {
            const double head[3] = {double(pos[0]) / 65536.0 + sc * (cs * head_rest[0] - sn * head_rest[1]),
                                    double(pos[1]) / 65536.0 + sc * (sn * head_rest[0] + cs * head_rest[1]),
                                    double(pos[2]) / 65536.0 - kStandLift * double(ratio) + sc * head_rest[2]};
            const double at[3] = {double(target[0]) / 65536.0, double(target[1]) / 65536.0, double(target[2]) / 65536.0 + 0.8};
            const double dx = at[0] - head[0], dy = at[1] - head[1];
            has = dx * dx + dy * dy < double(look_params.range) * look_params.range;
            if (has) look::aim(head, body_yaw, at, ls.yaw.x, look_params, yaw, pitch);
        }
        return look::frame(ls, has, yaw, pitch, look::clip_weight(clip), dt, look_params);
    }

    // ---- client
    // A piece's model file for a variant: the rig names the red one ("dragon-head.cub"); the black one is "black-dragon-head.cub"
    // (assets/models/db-black-*.cub).
    static constexpr const char* kPortraitHeadFile = "dragon-head_hud.cub";   // the head with its jaw at half size for the HUD frame
    static std::string piece_file(const std::string& file, uint8_t variant) {
        return variant == uint8_t(dragon::Variant::Black) ? "black-" + file : file;
    }
    // The file of a piece for a body index (0 red, 1 black, 2 and 3 the pet's, 4 the boss's dark red).
    static std::string body_piece_file(const std::string& file, int b) {
        return b == kDarkBody ? "dark-" + file : piece_file(file, uint8_t(b & 1));
    }

    void register_models() {
        int bad = 0;
        for (const auto& [node, file] : rig_models(files.text("data/dragon.rig.toml"))) {
            (void)node;
            for (uint8_t v = 0; v < 2; ++v) {
                const std::string f = piece_file(file, v);
                const KyubuResult r = m.add_model(id_of(f), "db-" + f);
                if (r != KY_OK && r != KY_E_DUPLICATE) ++bad;
            }
            const std::string dark = body_piece_file(file, kDarkBody);
            const KyubuResult rd = m.add_model(id_of(dark), "db-" + dark);
            if (rd != KY_OK && rd != KY_E_DUPLICATE) ++bad;
        }
        for (uint8_t v = 0; v < 2; ++v) {   // the HUD frame's head: head and jaw in one model
            const std::string f = piece_file(kPortraitHeadFile, v);
            const KyubuResult r = m.add_model(id_of(f), "db-" + f);
            if (r != KY_OK && r != KY_E_DUPLICATE) ++bad;
        }
        for (const auto& [node, file] : rig_models(pet_rig_text)) {   // the pet's half-size pieces (assets/models/db-[black-]pet-*.cub)
            (void)node;
            for (uint8_t v = 0; v < 2; ++v) {
                const std::string f = piece_file(file, v);
                const KyubuResult r = m.add_model(id_of(f), "db-" + f);
                if (r != KY_OK && r != KY_E_DUPLICATE) ++bad;
            }
        }
        for (int i = 0; i < dragon::den::kPileCount; ++i) {   // the five coin piles, keyed by their file names in assets/models
            const KyubuResult r = m.add_model(dragon::den::pile_id(i), dragon::den::kPileFiles[i]);
            if (r != KY_OK && r != KY_E_DUPLICATE) ++bad;
        }
        m.info("draconix: models registered (red and black dragons, %d coin piles), %d refused", dragon::den::kPileCount, bad);
        define_eggs();
        define_pet_items();
    }

    // The egg items' names and models (client side: Cube.exe names and draws items). The game's consumable `sub_type`s 64
    // and 65 are free; the loader refuses a key the game names itself.
    void define_eggs() {
        namespace egg = dragon::egg;
        const struct { int sub; const char* name; const char* model; const char* file; } eggs[] = {
            {egg::kSubRed, egg::kNameRed, egg::kModelRed, egg::kFileRed},
            {egg::kSubBlack, egg::kNameBlack, egg::kModelBlack, egg::kFileBlack},
        };
        for (const auto& e : eggs) {
            const KyubuResult mr = m.add_model(e.model, e.file);
            const KyubuResult ir = m.item_define(egg::kItemType, e.sub, egg::kMaterial, e.name, e.model);
            if ((mr != KY_OK && mr != KY_E_DUPLICATE) || ir != KY_OK) m.warn("draconix: egg item %s: model %d, item_define %d", e.name, int(mr), int(ir));
            else m.info("draconix: egg item %s defined (1/%d)", e.name, e.sub);
            const KyubuResult ur = m.item_on_use(egg::kItemType, e.sub, egg::kMaterial, &Draconix::on_egg_use, this);
            if (ur != KY_OK) m.warn("draconix: egg item %s: item_on_use %d", e.name, int(ur));
        }
    }

    // The pet items' names. The game writes "Pet: " before the name; no model, so the bag draws the game's pet box.
    void define_pet_items() {
        namespace egg = dragon::egg;
        for (int v = 0; v < 2; ++v) {
            const char* name = v ? egg::kPetNameBlack : egg::kPetNameRed;
            const KyubuResult r = m.item_define(egg::kPetType, egg::kPetSubType, v, name, nullptr);
            if (r != KY_OK) m.warn("draconix: pet item %s: item_define %d", name, int(r));
            else m.info("draconix: pet item %s defined", name);
        }
    }

    // After the model table is loaded, find the slots of the piles and of the game's skeleton head (pile e's skull).
    uint32_t pile_slot[dragon::den::kPileCount] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    uint32_t skull_slot = 0xFFFFFFFFu;
    bool draw_registered = false;
    static void KYUBU_CALL register_draw_task(void* user) {
        Draconix* d = static_cast<Draconix*>(user);
        if (d->draw_registered) return;
        KyubuId id = 0;
        const KyubuResult r = d->m.render_draw_register(&Draconix::on_draw, d, &id);
        if (r == KY_OK) d->draw_registered = true;
        else d->m.warn("draconix: the coin draw hook is not available (%d): no coins", int(r));
    }
    void find_pile_models() {
        int found = 0;
        for (int i = 0; i < dragon::den::kPileCount; ++i) {
            pile_slot[i] = m.model_slot(dragon::den::pile_id(i).c_str());
            if (pile_slot[i] != 0xFFFFFFFFu) ++found;
        }
        skull_slot = m.model_slot(dragon::den::kSkullModelId);
        m.info("draconix: coin piles loaded: %d of %d (slots %u %u %u %u %u), skeleton head slot %u", found, dragon::den::kPileCount,
               pile_slot[0], pile_slot[1], pile_slot[2], pile_slot[3], pile_slot[4], skull_slot);
    }

    // The coins, drawn by the render-loop callback (client only). Each zone's coins are kept under the zone, so a zone made again
    // replaces its own. A coin never changes after it is listed (the blocks cannot be mined): no block check, no sway, no collision.
    static constexpr float kCoinCullBlocks = 200.0f;   // piles further than this from the camera are not drawn
    struct DenCoins {
        int32_t anchor[3];
        std::vector<dragon::den::Coin> coins;
        std::vector<uint8_t> light;   // each pile's block light, as the terrain beside it has it; read a few piles a frame
        size_t light_next = 0;
    };
    static constexpr float kBodyFill = 0.22f;        // the body's least ambient light: its sides away from the den's lamps stay readable
    static constexpr uint8_t kCoinDarkLight = 5;     // the game's least light of an open block
    static constexpr size_t kCoinLightReads = 24;    // piles of a den whose light is read each frame
    std::mutex coin_mu;
    std::vector<DenCoins> coin_dens;
    std::vector<std::array<int32_t, 3>> coin_pending;   // anchors waiting, the first being made (under coin_mu)
    bool coin_worker = false;                           // a worker is draining coin_pending (under coin_mu)
    uint32_t coin_world = 0;                            // counts world exits: a plan begun before one is dropped (under coin_mu)
    std::future<void> coin_job;   // a den's plan is slow, so it is made off the game thread. Declared after what it uses: it joins first when the mod goes
    // The cost of the draw, measured once a world over the first frames with a pile in range (under coin_mu).
    static constexpr int kCoinTimeFrames = 300;
    bool coin_draw_logged = false;
    int coin_time_frames = 0;
    int64_t coin_time_piles = 0;
    double coin_time_ms = 0.0;
    void coins_clear() {
        std::lock_guard<std::mutex> lock(coin_mu);
        coin_dens.clear();
        coin_pending.clear();
        ++coin_world;
        coin_draw_logged = false;
        coin_time_frames = 0;
        coin_time_piles = 0;
        coin_time_ms = 0.0;
    }
    // The den at `anchor` has its coins listed once. The server side raises structure.built only on the server (single player), so the client
    // learns of a den from structure_find (tick) as well as from structure.built (a joined client).
    // Never waits for a plan: the den joins a queue, and one worker at a time drains it.
    void coins_ensure(int32_t ax, int32_t ay, int32_t az) {
        std::lock_guard<std::mutex> lock(coin_mu);
        for (const DenCoins& d : coin_dens)
            if (d.anchor[0] == ax && d.anchor[1] == ay && d.anchor[2] == az) return;
        for (const auto& a : coin_pending)
            if (a[0] == ax && a[1] == ay && a[2] == az) return;
        coin_pending.push_back({ax, ay, az});
        if (coin_worker) return;
        coin_worker = true;
        // the last worker cleared coin_worker under this lock and only returns after it, so replacing its future does not wait on a plan
        coin_job = std::async(std::launch::async, [this] { coins_work(); });
    }
    void coins_work() {
        for (;;) {
            std::array<int32_t, 3> a;
            uint32_t world;
            {
                std::lock_guard<std::mutex> lock(coin_mu);
                if (coin_pending.empty()) {
                    coin_worker = false;
                    return;
                }
                a = coin_pending.front();
                world = coin_world;
            }
            const auto p = den_plan(a[0], a[1], a[2]);
            DenCoins d{{a[0], a[1], a[2]}, dragon::den::coin_list(*p)};
            const size_t n = d.coins.size();
            d.light.assign(n, kCoinDarkLight);
            bool kept = false;
            {
                std::lock_guard<std::mutex> lock(coin_mu);
                if (world == coin_world) {
                    coin_dens.push_back(std::move(d));
                    coin_pending.erase(coin_pending.begin());
                    kept = true;
                }
            }
            if (kept) m.info("draconix: den at %d %d %d: %zu coins listed", a[0], a[1], a[2], n);
        }
    }
    // Row-vector layout as the game's: a point p (a row) maps to p * L + t, L's rows being the images of the x, y and z axes.
    struct Xf {
        float l[3][3];
        float t[3];
    };
    static Xf xf_mul(const Xf& a, const Xf& b) {   // apply a, then b
        Xf r;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) r.l[i][j] = a.l[i][0] * b.l[0][j] + a.l[i][1] * b.l[1][j] + a.l[i][2] * b.l[2][j];
        for (int j = 0; j < 3; ++j) r.t[j] = a.t[0] * b.l[0][j] + a.t[1] * b.l[1][j] + a.t[2] * b.l[2][j] + b.t[j];
        return r;
    }
    static void xf_matrix(const Xf& x, float out[16]) {
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) out[i * 4 + j] = x.l[i][j];
            out[i * 4 + 3] = 0.0f;
            out[12 + i] = x.t[i];
        }
        out[15] = 1.0f;
    }
    static void KYUBU_CALL on_draw(const KyubuDrawFrame* frame, void* user) {
        auto* self = static_cast<Draconix*>(user);
        const float h = std::sqrt(frame->forward[0] * frame->forward[0] + frame->forward[1] * frame->forward[1]);
        if (h > 0.01f) {   // the flight's keys are along the camera; looking straight down keeps the last heading
            self->cam_fx = frame->forward[0] / h;
            self->cam_fy = frame->forward[1] / h;
            self->cam_ok = true;
        }
        self->draw_coins(*frame);
    }
    // The light of the open blocks a pile stands in (it covers 2 x 2), the value the terrain's faces there are shaded from.
    bool coin_light(const dragon::den::Coin& c, uint8_t* out) const {
        int sum = 0, open = 0;
        for (int dy = 0; dy < 2; ++dy)
            for (int dx = 0; dx < 2; ++dx) {
                KyubuBlock b{};
                if (m.world_block(c.x + dx, c.y + dy, c.z + 1, &b) != KY_OK) continue;
                const uint32_t kind = b.type & KY_BLOCK_KIND_MASK;
                if (kind != KY_BLOCK_AIR && kind != KY_BLOCK_WATER) continue;
                sum += std::max<int>(b.color[0], kCoinDarkLight);
                ++open;
            }
        if (open == 0) return false;
        *out = uint8_t(sum / open);
        return true;
    }
    void draw_coins(const KyubuDrawFrame& f) {
        constexpr float kPileVoxels = 20.0f;    // a pile is 20 x 20 voxels = one block
        constexpr float cull2 = kCoinCullBlocks * kCoinCullBlocks;
        if (f.size < offsetof(KyubuDrawFrame, origin) + sizeof f.origin) return;   // a loader whose frame has no draw origin
        std::lock_guard<std::mutex> lock(coin_mu);
        const auto started = coin_draw_logged ? std::chrono::steady_clock::time_point{} : std::chrono::steady_clock::now();
        int drawn = 0;
        KyubuResult failed = KY_OK;
        for (DenCoins& z : coin_dens)   // a zone can load after its den is listed, so the lights are read again in turn
            for (size_t i = 0, n = std::min(kCoinLightReads, z.coins.size()); i < n; ++i) {
                coin_light(z.coins[z.light_next], &z.light[z.light_next]);
                z.light_next = (z.light_next + 1) % z.coins.size();
            }
        for (const DenCoins& z : coin_dens)
            for (size_t coin = 0; coin < z.coins.size(); ++coin) {
                const dragon::den::Coin& c = z.coins[coin];
                // whole units first: a float cannot hold a world position. A pile's middle is the corner its four blocks share.
                const float cx = float(double(int64_t(c.x) * 65536 + f.origin[0]) / 65536.0) + 1.0f;
                const float cy = float(double(int64_t(c.y) * 65536 + f.origin[1]) / 65536.0) + 1.0f;
                const float cz = float(c.z) + 1.0f;
                const float dx = cx - f.eye[0], dy = cy - f.eye[1], dz = cz - f.eye[2];
                const float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 > cull2) continue;
                // behind the camera: a pile two blocks wide cannot reach back in
                if (d2 > 16.0f && dx * f.forward[0] + dy * f.forward[1] + dz * f.forward[2] < -3.0f) continue;
                const int kind = dragon::den::coin_kind(c);
                if (pile_slot[kind] == 0xFFFFFFFFu) continue;
                const float s = c.scale / kPileVoxels, cs = std::cos(c.yaw) * s, sn = std::sin(c.yaw) * s;
                // pile voxels -> blocks: scale, turn about z; the pile's middle (10, 10) goes on the block's middle, its foot on the top
                Xf pile = {{{cs, sn, 0}, {-sn, cs, 0}, {0, 0, s}}, {0, 0, 0}};
                pile.t[0] = cx - (10.0f * pile.l[0][0] + 10.0f * pile.l[1][0]);
                pile.t[1] = cy - (10.0f * pile.l[0][1] + 10.0f * pile.l[1][1]);
                pile.t[2] = cz;
                float mat[16];
                xf_matrix(pile, mat);
                KyubuModelLook look{};
                look.size = sizeof look;
                look.flags = KY_MODEL_LOOK_CHUNK_LIGHTS;
                look.opacity = 1.0f;
                look.block_light = float(z.light[coin]) / 255.0f;
                look.shininess = 1.0f;   // the gold shimmers as the gold blocks do
                look.light_block[0] = c.x;
                look.light_block[1] = c.y;
                KyubuResult r = m.render_model_draw_look(&f, int32_t(pile_slot[kind]), mat, look);
                if (r == KY_E_UNAVAILABLE) r = m.render_model_draw(&f, int32_t(pile_slot[kind]), mat);
                if (r == KY_OK) ++drawn;
                else failed = r;
                if (kind == dragon::den::kPileWithHead && skull_slot != 0xFFFFFFFFu) {
                    // the seat: head voxel (x, y, z) -> pile voxel (18 - x, 18 - y, 4 + z)
                    const Xf seat = {{{-1, 0, 0}, {0, -1, 0}, {0, 0, 1}}, {18, 18, 4}};
                    xf_matrix(xf_mul(seat, pile), mat);
                    look.shininess = 0.0f;   // bone
                    if (m.render_model_draw_look(&f, int32_t(skull_slot), mat, look) == KY_E_UNAVAILABLE)
                        m.render_model_draw(&f, int32_t(skull_slot), mat);
                }
            }
        if (!coin_draw_logged && (drawn > 0 || failed != KY_OK)) {
            coin_time_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            coin_time_piles += drawn;
            if (++coin_time_frames == kCoinTimeFrames || failed != KY_OK) {
                coin_draw_logged = true;
                m.info("draconix: coin draw: %.0f piles a frame took %.2f ms a frame over %d frames (last refusal %d)",
                       double(coin_time_piles) / coin_time_frames, coin_time_ms / coin_time_frames, coin_time_frames, int(failed));
            }
        }
    }

    // The bodies are defined on a worker thread while the world loads, not when the first dragon appears. A world's id map can renumber
    // the models, so a body is defined again only when the slots of its pieces have changed. Game thread, except the job itself.
    struct BodyJob {
        uint8_t variant = 0;
        std::vector<uint32_t> slots;
        std::future<KyubuBody> result;
    };
    BodyJob body_job;
    bool bodies_wanted = false;

    static void KYUBU_CALL prepare_bodies_task(void* user) { static_cast<Draconix*>(user)->prepare_bodies(); }
    void prepare_bodies() {
        bodies_wanted = true;
        for (int v = 0; v < kBodies; ++v)
            if (defined[v] && !body[v]) defined[v] = false;   // one that failed gets another try in each world
    }

    std::vector<uint32_t> piece_slots(const std::vector<std::pair<std::string, std::string>>& models, int b) const {
        std::vector<uint32_t> slots;
        slots.reserve(models.size());
        for (const auto& [node, file] : models) {
            (void)node;
            slots.push_back(m.model_slot(id_of(body_piece_file(file, b)).c_str()));
        }
        return slots;
    }

    // Takes a finished job, then starts the next body that needs one.
    void bodies_frame() {
        if (body_job.result.valid()) {
            if (body_job.result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            const uint8_t v = body_job.variant;
            body[v] = body_job.result.get();
            body_slots[v] = std::move(body_job.slots);
            defined[v] = true;
        }
        if (!bodies_wanted || !posed) return;
        std::vector<std::pair<std::string, std::string>> models[kBodies];
        std::vector<uint32_t> slots[kBodies];
        for (uint8_t v = 0; v < kBodies; ++v) {
            models[v] = rig_models(rig_of_body(v));
            slots[v] = piece_slots(models[v], v);
            if (defined[v] && slots[v] != body_slots[v]) defined[v] = false, body[v] = 0;
        }
        for (uint8_t v = 0; v < kBodies; ++v) {
            if (defined[v]) continue;
            if (v >= kPetBody && v < kDarkBody && pet_rig_text.empty()) continue;   // the pet wears the boss's body
            body_job.variant = v;
            body_job.slots = slots[v];
            std::vector<std::string> nodes;
            nodes.reserve(models[v].size());
            for (const auto& [node, file] : models[v]) {
                (void)file;
                nodes.push_back(node);
            }
            body_job.result = std::async(std::launch::async, [this, v, nodes = std::move(nodes), piece = slots[v]] { return define_body(v, nodes, piece); });
            return;
        }
        bodies_wanted = false;
    }

    // 1: being made, 0: ready, -1: this body cannot be made.
    int body_state(uint8_t variant) {
        if (!posed) return -1;
        if (body_job.result.valid() && body_job.variant == variant) return 1;
        if (!defined[variant]) {
            bodies_wanted = true;
            return 1;
        }
        return body[variant] ? 0 : -1;
    }

    // On the worker thread: reads only what does not change once the mod is up (the rig text, the pack, the mod's files).
    KyubuBody define_body(uint8_t variant, const std::vector<std::string>& nodes, const std::vector<uint32_t>& slots) const {
        std::vector<std::string> names, texts;
        for (const char* c : kClips) {
            names.push_back(c);
            texts.push_back(files.text(std::string("data/") + c + ".anim.toml"));
        }
        std::vector<KyubuBodyPiece> pieces;
        pieces.reserve(nodes.size());
        for (size_t i = 0; i < nodes.size(); ++i) pieces.push_back({nodes[i].c_str(), slots[i]});
        std::vector<KyubuBodyClip> clips;
        for (size_t i = 0; i < names.size(); ++i) clips.push_back({names[i].c_str(), texts[i].c_str()});
        KyubuBodyDesc d = {};
        static const char* const body_names[kBodies] = {"dragon", "black_dragon", "dragon_pet", "black_dragon_pet", "dark_dragon"};
        d.name = body_names[variant];
        d.rig_text = rig_of_body(variant).c_str();
        d.piece_count = uint32_t(pieces.size());
        d.pieces = pieces.data();
        d.clip_count = uint32_t(clips.size());
        d.clips = clips.data();
        d.clip_pack = poser.clip_pack.data();
        d.clip_pack_size = uint32_t(poser.clip_pack.size());
        char why[512] = {};
        KyubuBody out = 0;
        const auto t0 = std::chrono::steady_clock::now();
        const KyubuResult r = m.body_define(d, &out, why, sizeof why);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        m.info("draconix: body_define %s -> %d (%u pieces, %u clips, %.1f ms) %s", d.name, int(r), unsigned(pieces.size()), unsigned(clips.size()), ms, why);
        return r == KY_OK ? out : 0;
    }

    static void print_to(KyubuPrintFn print, void* ctx, const std::string& s) {
        if (print) print(ctx, s.c_str());
    }

    // ---- the den. Both sides register the generator and take structure.built: the side that makes a
    // zone runs them (the server side where it is active, a joined client for its own zones).
    void den_init() {
        const KyubuApi* api = m.api();
        if (api->size < offsetof(KyubuApi, structure_find) + sizeof(void*)) {
            m.warn("draconix: this loader has no structures: no dens");
            return;
        }
        const KyubuResult r = api->structure_register(m.handle(), "den", &den_generator, const_cast<KyubuApi*>(api));
        if (r != KY_OK) m.warn("draconix: the den's generator was not registered (%d): no dens", int(r));
        m.on("structure.built", [this](KyubuEvent& e) { den_built(e); });
    }

    // A zone was made with part of a den in it: den.hpp's shape_zone recolours the rock round its cuts and, in the anchor's zone,
    // cuts the hole's top and lays the hood on the real ground, through the worldgen calls on the zone being made.
    struct DenZone {   // den.hpp's zone access
        const kyubu::Mod& m;
        bool get(int32_t x, int32_t y, int32_t z, dragon::den::ZoneBlock& out) const {
            KyubuBlock b = {};
            if (m.worldgen_block_get(x, y, z, &b) != KY_OK) return false;
            out = {{b.color[0], b.color[1], b.color[2]}, b.type};
            return true;
        }
        bool set(int32_t x, int32_t y, int32_t z, const dragon::den::ZoneBlock& b) const {
            return m.worldgen_block_set(x, y, z, KyubuBlock{{b.color[0], b.color[1], b.color[2]}, b.type}) == KY_OK;
        }
        // Many blocks in one call each way; false from a loader without them, and den.hpp then goes block by block.
        bool get_many(dragon::den::ZoneCell* cells, uint32_t count) const {
            return m.worldgen_blocks_get(reinterpret_cast<KyubuWorldgenCell*>(cells), count) == KY_OK;
        }
        bool set_many(const dragon::den::ZoneCell* cells, uint32_t count, uint32_t* written) const {
            return m.worldgen_blocks_set(reinterpret_cast<const KyubuWorldgenCell*>(cells), count, written) == KY_OK;
        }
        bool top(int32_t x, int32_t y, int32_t& z) const { return m.worldgen_ground_height(x, y, &z) == KY_OK; }
        // the grass and flowers of one column from z0 up to z1 (plants are not blocks: the cut ground leaves them hanging); an older
        // loader without the call leaves them
        uint32_t remove_plants(int32_t x, int32_t y, int32_t z0, int32_t z1) const {
            const int32_t lo[3] = {x, y, z0}, hi[3] = {x, y, z1};
            uint32_t n = 0;
            return m.worldgen_plants_remove(lo, hi, &n) == KY_OK ? n : 0u;
        }
    };
    void den_built(KyubuEvent& e) {
        if (!e.data || e.data_size < sizeof(KyubuStructureBuiltData)) return;
        const auto& d = *static_cast<const KyubuStructureBuiltData*>(e.data);
        if (!d.id || std::strcmp(d.id, kDenId) != 0) return;
        const auto p = den_plan(d.anchor[0], d.anchor[1], d.anchor[2]);
        DenZone zone{m};
        const dragon::den::ZoneShaped r = dragon::den::shape_zone(*p, d.zone_x * 256, d.zone_y * 256, zone);
        if (r.base != dragon::den::kNone)
            m.info("draconix: den at %d %d %d (%s dragon): zone %d %d: %u blocks written, the hood's sill at %+d (ground at the hole %+d, "
                   "highest under the hood %+d, in front %+d to %+d), opening toward yaw %.0f, its steps %d short of the ground: %u blocks, "
                   "%u rock blocks recoloured, %u plants removed, %u tree blocks cleared",
                   d.anchor[0], d.anchor[1], d.anchor[2], p->black ? "black" : "red", d.zone_x, d.zone_y, d.blocks, r.base, r.place.ground_hole,
                   r.place.under, r.place.front_low, r.place.front, double(p->yaw_of(r.place.hood.open_a)), r.place.short_by, r.hood,
                   r.recoloured, r.plants, r.trees);
        else
            m.info("draconix: den at %d %d %d (%s dragon): zone %d %d: %u blocks written, %u rock blocks recoloured", d.anchor[0],
                   d.anchor[1], d.anchor[2], p->black ? "black" : "red", d.zone_x, d.zone_y, d.blocks, r.recoloured);
        if (m.side() == KY_SIDE_CLIENT) coins_ensure(d.anchor[0], d.anchor[1], d.anchor[2]);
        if (m.side() == KY_SIDE_SERVER && p->spot_in_zone(d.zone_x * 256, d.zone_y * 256)) natural_dragon(d, *p);
    }

    // The den's dragon: recorded by the zone that holds the room's centre (server side). The level is the dungeon's (worldgen_site,
    // the zone being made). The game deletes a creature more than 220 blocks from every player (its despawn distance, 200, plus 20)
    // and dens are built further out than that, so tick() makes the dragon only once a player is within kNaturalNear of its spot,
    // and makes it again if the game despawned it. A slain dragon stays dead until the world is left.
    struct NaturalDragon {
        dragon::SpawnRequest req = {};
        int tries = 0;
        double wait = 0;     // seconds to the next try after a refusal
        bool live = false;   // has a walker
        bool done = false;   // slain, or refused kNaturalTries times
    };
    static constexpr int kNaturalTries = 40;             // half a second apart, for a zone that is still loading
    static constexpr double kNaturalNear = 170.0;        // blocks: well inside the game's 220
    static constexpr double kNaturalKillRange = 200.0;   // blocks: a dragon gone with a player this near was killed, not despawned
    static constexpr double kAnnounceS = 1.0;            // how often the clients are told of a natural dragon (a late joiner hears it)
    std::mutex natural_mu;
    std::vector<NaturalDragon> natural_queue;
    std::vector<std::array<int32_t, 3>> natural_anchors;   // the dens whose dragon is recorded
    bool natural_reset = false;                            // the world was left: den_dragons goes at the next tick
    std::vector<NaturalDragon> den_dragons;                // game thread only

    bool natural_anchors_empty() {
        std::lock_guard<std::mutex> lock(natural_mu);
        return natural_anchors.empty();
    }

    void natural_world_exit() {
        std::lock_guard<std::mutex> lock(natural_mu);
        natural_queue.clear();
        natural_anchors.clear();
        natural_reset = true;
    }

    // The distance in blocks from a world place to the nearest living player (`players`, read this tick); negative with none.
    double nearest_player(const int64_t pos[3]) const {
        double best = -1.0;
        for (const PlayerInfo& p : players) {
            double sum = 0.0;
            for (int k = 0; k < 3; ++k) {
                const double d = double(p.pos[k] - pos[k]) / 65536.0;
                sum += d * d;
            }
            if (best < 0.0 || sum < best) best = sum;
        }
        return best < 0.0 ? -1.0 : std::sqrt(best);
    }

    // Whether a walker's creature, gone from the map, was killed: its last hp was 0, or a player was within kNaturalKillRange (the game's
    // despawn distance is 220 blocks from every player, so a dragon gone with a player that near did not despawn).
    bool slain(const Walker& w) const {
        const double dist = nearest_player(w.last_pos);
        return !(w.last_hp > 0.0f) || (dist >= 0.0 && dist <= kNaturalKillRange);
    }

    // A walker's creature no longer exists. Killed: its den stays empty. Despawned: the den makes it again when a player returns.
    void natural_gone(const Walker& w) {
        if (w.den < 0 || size_t(w.den) >= den_dragons.size()) return;
        NaturalDragon& d = den_dragons[size_t(w.den)];
        d.live = false;
        const double dist = nearest_player(w.last_pos);
        d.done = slain(w);
        m.info("draconix: a den's dragon is gone (nearest player %.0f blocks, hp %.0f): %s", dist, double(w.last_hp),
               d.done ? "slain, its den stays empty" : "despawned, it returns with a player");
    }

    // ---- the egg a dead dragon drops. One roll per slain dragon (game thread, server side); a success queues one egg of
    // the dragon's colour at the place it died, and world_step drops it (world_drop_item works inside a World step only).
    dragon::egg::DropQueue egg_drops;
    dragon::egg::Roller egg_roll{uint32_t(std::chrono::steady_clock::now().time_since_epoch().count())};

    // A hidden switch for testing, in no config: while a file named always_egg is in the mod's data folder (kyubu/data/draconix), every
    // slain dragon drops an egg. Looked for at each kill, so it takes effect without a restart.
    bool always_egg() const {
        char dir[512] = {};
        if (m.api()->mod_data_dir(m.handle(), dir, sizeof dir) != KY_OK) return false;
        return std::ifstream(std::string(dir) + "/always_egg").good();
    }

    void egg_on_gone(const Walker& w) {
        if (!w.walk.placed || !slain(w)) return;
        const float r = egg_roll.unit();
        const bool always = always_egg();
        const bool win = always || dragon::egg::wins(r, tuning.egg_chance);
        m.info("draconix: egg roll %.3f against %.2f%s: %s (%s dragon)", double(r), double(tuning.egg_chance), always ? " (always_egg on)" : "", win ? "an egg drops" : "no egg",
               w.variant == uint8_t(dragon::Variant::Black) ? "black" : "red");
        if (win) egg_drops.add(w.variant, w.last_pos);
    }

    void egg_drop_step() {
        if (egg_drops.size() == 0) return;
        egg_drops.pump(
            [this](const dragon::egg::Drop& d) {
                const dragon::egg::Item it = dragon::egg::item_of(d.variant);
                KyubuItem item = {};
                item.size = sizeof item;
                item.type = it.type;
                item.sub_type = it.sub_type;
                item.rarity = it.rarity;
                item.material = it.material;
                item.modifier = it.modifier;
                item.level = it.level;
                const KyubuResult r = m.world_drop_item(item, d.pos);
                if (r == KY_OK) {
                    m.info("draconix: egg dropped: %s at %.1f %.1f %.1f (step %d)", d.variant == uint8_t(dragon::Variant::Black) ? "black" : "red",
                           double(d.pos[0]) / 65536.0, double(d.pos[1]) / 65536.0, double(d.pos[2]) / 65536.0, d.tries + 1);
                    return dragon::egg::Try::Done;
                }
                return r == KY_E_NOT_FOUND ? dragon::egg::Try::Retry : dragon::egg::Try::Refused;   // the zone is still streaming in: next step
            },
            [this](const dragon::egg::Drop& d, dragon::egg::Try t) {
                m.warn("draconix: egg of a %s dragon not dropped (%s after %d steps)", d.variant == uint8_t(dragon::Variant::Black) ? "black" : "red",
                       t == dragon::egg::Try::Refused ? "refused" : "zone never loaded", d.tries + 1);
            });
    }

    // ---- the egg in the world.
    // Server side: a still game creature (Egg entity, hostile type 6) the players can hit. Its hp is raised so that no hit kills it; each hit
    // is told by the hp it took, counted, healed, and told to the clients. At `egg_hits` the clients are told it broke, and 0.3 s later its hp
    // is written to 0, so that the game removes it (the clients have taken the body's size down by then: see egg_news).
    struct EggWalker {
        KyubuCreature h = 0;
        int64_t reply_to = -1;   // the placer's connection, told the egg's id once it is in the map
        int64_t id = 0;
        uint8_t variant = 0;
        bool known = false;      // hp raised and the clients told
        bool dying = false;      // the break was told; the hp goes to 0 when kill_in runs out
        double kill_in = 0;
        float full = 0;
        dragon::egg::Counter counter;
        std::vector<dragon::egg::ThreatEntry> threat;   // its threat map at the last tick (who hit it last: 5.4)
        int64_t placer = 0;                             // the player who placed it (its connection's player; the nearest player in single-player)
    };
    std::vector<EggWalker> egg_walkers;

    // A hatch waiting for the game to build the breaker's companion (creature.pet_built), which is then set down where the egg stood.
    struct PendingHatch {
        int64_t breaker = 0;
        int64_t feet[3] = {0, 0, 0};
        float yaw = 0;
        uint8_t variant = 0;
        double ttl = 20.0;   // seconds the companion may take
    };
    std::vector<PendingHatch> hatches;
    int hatch_hold_ms = 0;                        // the `hatch` clip's length, read on the server side
    static constexpr float kHatchHoldMargin = 0.15f;   // seconds past the clip: the clients start it a moment after the companion is built

    std::vector<dragon::egg::ThreatEntry> read_threat(KyubuCreature c) const {
        KyubuThreat list[64];
        uint32_t n = 0;
        if (m.creature_threat_list(c, list, 64, &n) != KY_OK) n = 0;
        std::vector<dragon::egg::ThreatEntry> out;
        for (uint32_t i = 0; i < std::min(n, 64u); ++i) {
            dragon::egg::ThreatEntry t;
            t.who = list[i].id;
            t.threat = list[i].value;
            out.push_back(t);
        }
        return out;
    }

    // The player nearest a point (world units) among the players read last, 0 for none.
    int64_t nearest_player_id(const int64_t pos[3]) const {
        int64_t best = 0;
        double best_d = 1e300;
        for (const PlayerInfo& p : players) {
            const double dx = double(p.pos[0] - pos[0]), dy = double(p.pos[1] - pos[1]);
            if (dx * dx + dy * dy < best_d) {
                best_d = dx * dx + dy * dy;
                best = p.id;
            }
        }
        return best;
    }

    // The egg broke: who gets the pet is the player whose hit took its last hp (a pet's hit counts for its owner; with no player, the placer;
    // with no placer, the nearest player). Every client is told; the breaker's client equips the pet.
    void egg_hatched(const EggWalker& e, const KyubuCreatureInfo& info, const std::vector<dragon::egg::ThreatEntry>& now) {
        std::vector<int64_t> ids;
        for (const PlayerInfo& p : players) ids.push_back(p.id);
        const int64_t hitter = dragon::egg::last_hitter(e.threat, now);
        int64_t breaker = dragon::egg::breaker_of(hitter, ids, pet_owner, e.placer);
        if (!breaker) breaker = nearest_player_id(info.pos);
        m.info("draconix: egg %lld hatches: hitter %lld, placer %lld -> pet for %lld", (long long)e.id, (long long)hitter, (long long)e.placer, (long long)breaker);
        for (const dragon::egg::ThreatEntry& t : now) {   // who hit it, and how much each one's threat is now (and was a tick ago)
            float was = 0.0f;
            for (const dragon::egg::ThreatEntry& b : e.threat)
                if (b.who == t.who) was = b.threat;
            m.info("draconix: egg %lld threat: %lld %.2f (was %.2f)", (long long)e.id, (long long)t.who, double(t.threat), double(was));
        }
        if (!breaker) return;
        dragon::egg::HatchMsg msg = {};
        msg.egg = e.id;
        msg.breaker = breaker;
        msg.pos[0] = info.pos[0];
        msg.pos[1] = info.pos[1];
        msg.pos[2] = info.pos[2] - int64_t(dragon::egg::kBox[2] * 0.5f * 65536.0f);   // the shell's feet
        msg.yaw = info.body_yaw;
        msg.variant = e.variant;
        m.send(dragon::egg::kHatchChannel, KY_CONN_ALL_CLIENTS, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&msg), sizeof msg));
        PendingHatch h;
        h.breaker = breaker;
        for (int k = 0; k < 3; ++k) h.feet[k] = msg.pos[k];
        h.yaw = msg.yaw;
        h.variant = e.variant;
        hatches.push_back(h);
    }

    // A Dragon pet has twice the game's hp, on the game's curve, red and black. The game writes the multiplier (100) every time it builds
    // the companion, so it is raised on every build (pet.hpp raised_hp_multiplier never stacks). A new companion has the hp of the multiplier of 100, so its first raise
    // scales the hp with it (a full pet stays full); a rebuild of the same creature (its item changed) keeps the hp it has, as the game does, capped at the new max.
    // The 20 s return after a death does not rebuild: the game fills it at the raised multiplier.
    void pet_raise_hp(int64_t id) {
        KyubuCreature c = 0;
        KyubuCreatureInfo info = {};
        if (!creature_by_id(id, c, info)) {
            m.warn("draconix: dragon pet %lld is not in the world: its hp is not raised", (long long)id);
            return;
        }
        const float mul = info.hp_multiplier, hp = info.hp;
        PetWalker* w = pet_walker_of(id);
        const float to = dragon::pet::raised_hp_multiplier(mul);
        if (!(mul > 0.0f) || mul >= 1.0e6f || to == mul || (w && w->hp_mul_written == mul)) {   // the last: the value this mod wrote, not the game's
            m.info("draconix: dragon pet %lld hp multiplier %.1f stays (hp %.1f)", (long long)id, double(mul), double(hp));
            return;
        }
        float hp2 = (hp > 0.0f && !(w && w->hp_raised)) ? hp * (to / mul) : hp;
        const KyubuResult mr = m.creature_hp_multiplier_set(c, to);
        if (mr != KY_OK) {
            m.warn("draconix: dragon pet %lld hp multiplier not set -> %d", (long long)id, int(mr));
            return;
        }
        const float max_new = m.creature_get(c, info) == KY_OK ? info.max_hp : 0.0f;
        if (max_new > 0.0f && max_new < 1.0e9f && hp2 > max_new) hp2 = max_new;
        set_hp(c, hp2);
        if (w) { w->hp_raised = true; w->hp_mul_written = to; }
        m.info("draconix: dragon pet %lld hp multiplier %.1f -> %.1f, hp %.1f -> %.1f (max %.1f)", (long long)id, double(mul), double(to), double(hp), double(hp2), double(max_new));
    }

    // The game built or rebuilt a companion from a pet item (server side). A Dragon pet is always rooted (its movement is the mod's) and
    // has the hit box of its body; the one a hatch waits for is set down where the egg stood, facing as the egg did.
    void pet_built(KyubuEvent& e) {
        if (!e.data || e.data_size < sizeof(KyubuPetBuiltData)) return;
        const auto* d = static_cast<const KyubuPetBuiltData*>(e.data);
        if (!dragon::egg::is_dragon_pet_item(d->item.type, d->item.sub_type)) {   // a swap to another pet rebuilds the same creature under the same id
            for (size_t i = 0; i < pet_walkers.size(); ++i)
                if (pet_walkers[i].id == d->creature_id) {
                    pet_release(i, d->creature);
                    break;
                }
            return;
        }
        const KyubuResult fr = m.creature_set_flags(d->creature, KY_CREATURE_ROOTED);
        m.info("draconix: dragon pet %lld built for %lld (item level %d material %d): rooted %d", (long long)d->creature_id, (long long)d->owner_id,
               int(d->item.level), int(d->item.material), int(fr));
        {   // the mod walks it; a rebuild keeps the id, so the walker stays and takes the creature's place again
            PetWalker* pw = pet_walker_of(d->creature_id);
            if (!pw) {
                pet_walkers.emplace_back();
                pw = &pet_walkers.back();
                pw->id = d->creature_id;
            }
            pw->owner = d->owner_id;
            pw->colour = dragon::pet::colour_of_material(int(d->item.material));
            pw->walk.placed = false;
            pw->mover = move::Mover{};
            pw->follow = dragon::pet::Follow{};
            KyubuCreatureInfo ci = {};
            int level = int(d->item.level);
            if (m.creature_get(d->creature, ci) == KY_OK && ci.level > 0) level = ci.level;   // the game's, capped by the owner's
            pw->tier = -1;   // the box is written again at every rebuild
            pet_size(*pw, d->creature, level);
        }
        pet_raise_hp(d->creature_id);
        const PetWalker* sized = pet_walker_of(d->creature_id);
        const double lift = sized ? sized->lift : kStandLift * double(dragon::body_ratio(tuning.pet_scale));
        for (size_t i = 0; i < hatches.size(); ++i) {
            if (hatches[i].breaker != d->owner_id) continue;
            const PendingHatch h = hatches[i];
            hatches.erase(hatches.begin() + long(i));
            const int64_t at[3] = {h.feet[0], h.feet[1], h.feet[2] + int64_t(lift * 65536.0)};
            const KyubuResult tr = m.creature_teleport(d->creature, at);
            const KyubuResult yr = m.creature_set_yaw(d->creature, h.yaw);
            if (PetWalker* pw = pet_walker_of(d->creature_id)) {   // it stands until the wake-up clip has played
                if (hatch_hold_ms <= 0) hatch_hold_ms = dragon::egg::clip_duration_ms(files.text("data/hatch.anim.toml"));
                pw->hatch_s = float(hatch_hold_ms > 0 ? hatch_hold_ms : 5500) * 0.001f + kHatchHoldMargin;
                pw->atk = dragon::pet::Attack{};
                ++pw->seq;
            }
            m.info("draconix: dragon pet %lld set down at the egg's place %.1f %.1f %.1f yaw %.0f -> teleport %d yaw %d", (long long)d->creature_id,
                   double(at[0]) / 65536.0, double(at[1]) / 65536.0, double(at[2]) / 65536.0, double(h.yaw), int(tr), int(yr));
            break;
        }
    }

    // ---- the pet's walk. The game's pet is ROOTED (pet_built), so its own AI neither walks it nor starts its attacks;
    // each tick the boss's mover (move.hpp) walks it at pet_scale on the game's follow distances (egg/pet.hpp) and writes its place with the velocity
    // zeroed, as the boss's is. The pick (gait, turn) goes to the clients on draconix:pet, which play the clips.
    struct PetWalker {
        int64_t id = 0, owner = 0;
        int64_t rested_tid = 0;  // the dragon it last left be because it was not engaged (logged once)
        uint8_t colour = 0;
        float hp_mul_written = 0.0f;   // the multiplier pet_raise_hp last wrote: a build event that finds it again has not been through the game's setup
        bool hp_raised = false;  // its hp has been scaled with the raised multiplier (pet_raise_hp): later builds keep the hp
        int tier = -1;           // the size tier it was set up for (growth.hpp); -1: not yet
        float scale = 0.0f;      // the body's blocks a voxel at that tier
        double lift = 0.0;       // the body's ground is this far under the creature's place
        dragon::SteerParams steer;   // its own: the body is 190 voxels x scale long
        dragon::pet::FightParams fp; // its reaches at that size
        dragon::walk::ServerWalk walk;
        move::Mover mover;
        dragon::pet::Follow follow;
        dragon::path::Nav nav;   // the route round what blocks its straight line
        dragon::path::WalkCheck walk_check;   // in the air: is there a walk to its owner from the ground under it
        bool owner_climbing = false;          // the last state logged
        dragon::pet::Flight fly; // up while its owner climbs, and where no walk leads
        bool swimming = false;   // deep water under it (swim.hpp)
        float swim_level = dragon::pet::kAfloat;   // the depth it is going to in water: feet, blocks
        dragon::pet::Strand strand;   // the last-resort teleport
        float max_seen = 0.0f;   // the highest hp seen: the regeneration's max when Creature::maxHp cannot be called
        double regen_log = 0.0, regen_s = 0.0;   // the regeneration's log timer, and the seconds it has run
        float regen_from = 0.0f;
        bool regen_on = false;
        state::StateMsg told = {};
        bool told_any = false;
        float since_told = 0.0f;
        int logged_gait = 0;   // the gait last logged (Stand: the start is not logged)
        float hatch_s = 0.0f;  // seconds of the wake-up left: it stands and neither follows nor fights
        bool shown_fast = false;   // the gallop clip is on (pet::shown_pick)
        bool just_landed = false;  // it touched down this tick: the walk starts on the next
        // the fight
        KyubuCreature hnd = 0;
        dragon::pet::Cooldowns cd;
        dragon::pet::Attack atk;
        look::State look;
        bool look_owner = false;   // no enemy and its owner is close: it looks at them
        float follow_extra = 0.0f; // blocks its size adds to the follow distances (growth.hpp)
        uint32_t seq = 0;          // goes up each time the server side starts or ends a clip (state.hpp)
        uint32_t bites = 0;        // the bites that have landed on something (the clients chomp on each new one)
        uint32_t bite_n = 0, bite_counted = 0, flame_n = 0, flame_ticks = 0;
        float engage_s = 0.0f;     // seconds walking at its target without reaching it
        float pause_s = 0.0f;      // it has given up on a target it cannot reach: it follows its owner until this runs out
        int64_t tid = 0;           // the target of the clip that plays
        // ridden by its owner
        bool riding = false;       // its owner's mode was the ride at the last tick
        double ride_px = 0.0, ride_py = 0.0;   // its owner's place then, blocks
        float ride_speed = 0.0f;   // the owner's ground speed, smoothed: the pet shows the walk or the gallop for it
        float ride_s = 0.0f;       // seconds ridden
        uint8_t ride_clip = uint8_t(brain::Clip::Move);   // the clip the rider's flight calls for (Move: the walk for its speed)
        bool drop = false;         // its owner just got off: it is placed where it is and falls from there
        bool dropping = false;     // that fall is under way (logged when it is down)
        bool owner_away = false;   // its owner is not in the World (left the server); logged when it goes and when it is back
        bool waits_owner = false;  // not placed yet: its owner is not in open air (logged once)
        float drop_v = 0.0f;       // how fast its owner was going down then, blocks a second
    };
    std::vector<PetWalker> pet_walkers;

    // Set a pet up for the size of its level: the body's scale, the steering's body, the reaches, and the hit box (written again: the game may
    // rewrite it at a rebuild, so pet_built forces it by clearing the tier). True when the size changed.
    bool pet_size(PetWalker& w, KyubuCreature h, int level) {
        namespace pt = dragon::pet;
        const int tier = pt::tier_of(level);
        if (tier == w.tier) return false;
        const int before = w.tier;
        w.tier = tier;
        w.scale = pt::scale_at(level, tuning.pet_scale);
        w.lift = kStandLift * double(dragon::body_ratio(w.scale));
        w.steer.body_length = w.scale * 190.0f;
        w.steer.leg_height = 0.25f * w.steer.body_length;
        w.steer.stairs = true;   // what its route search calls walkable, its legs must walk
        w.steer.accel = pt::kGroundAccel;
        w.steer.decel = pt::kGroundDecel;
        w.fp = fight_params_at(w.scale);
        const float bw = pt::box_width_at(level);
        const float box[3] = {bw, bw, float(2.0 * w.lift)};   // the box stands on the ground as the body's feet do
        const KyubuResult br = m.creature_box_set(h, box);
        m.info("draconix: dragon pet %lld level %d: tier %d (was %d), %.1f blocks long, scale %.4f, box %.2f x %.2f, bite reach %.2f +%.2f at rate %.2f, flame %.2f to %.2f -> box %d",
               (long long)w.id, level, tier, before, double(pt::length_at(level)), double(w.scale), double(bw), double(box[2]), double(w.fp.bite_reach),
               double(w.fp.bite_slack), double(w.fp.bite_rate), double(w.fp.flame_min), double(w.fp.flame_max), int(br));
        return true;
    }

    PetWalker* pet_walker_of(int64_t id) {
        for (PetWalker& w : pet_walkers)
            if (w.id == id) return &w;
        return nullptr;
    }

    // The creature is no longer a Dragon: the game's AI gets it back. The loader keeps the root flag by id, so the game's rebuild does not clear it.
    void pet_release(size_t index, KyubuCreature h) {
        const int64_t id = pet_walkers[index].id;
        KyubuCreatureInfo info = {};
        const uint32_t flags = m.creature_get(h, info) == KY_OK ? info.flags : uint32_t(KY_CREATURE_ROOTED);
        const KyubuResult r = m.creature_set_flags(h, flags & ~uint32_t(KY_CREATURE_ROOTED));
        pet_walkers.erase(pet_walkers.begin() + long(index));
        m.info("draconix: pet %lld is no longer a dragon: walker dropped, unrooted -> %d", (long long)id, int(r));
    }

    // The game's regeneration, given back: a tenth of the max hp a second (CompanionBehavior skips for a rooted pet), and only while the pet is not
    // fighting (pet_tick).
    void pet_regen(PetWalker& w, KyubuCreature h, const KyubuCreatureInfo& info, double dt) {
        float max_hp = info.max_hp;
        const bool from_game = max_hp > 0.0f && max_hp <= 1.0e9f;
        if (!from_game) {
            w.max_seen = std::max(w.max_seen, info.hp);
            max_hp = w.max_seen;
        }
        const float next = dragon::pet::regen_hp(info.hp, max_hp, float(dt));
        if (next == info.hp) return;
        if (set_hp(h, next) != KY_OK) return;
        if (!w.regen_on) {
            w.regen_on = true;
            w.regen_s = 0.0;
            w.regen_from = info.hp;
            m.info("draconix: dragon pet %lld regenerates: hp %.1f of %.1f (max %s)", (long long)w.id, double(next), double(max_hp), from_game ? "from the game" : "seen");
        }
        w.regen_s += dt;
        if (next >= max_hp) {
            w.regen_on = false;
            m.info("draconix: dragon pet %lld regeneration done: hp %.1f -> %.1f in %.1f s", (long long)w.id, double(w.regen_from), double(next), w.regen_s);
        }
    }

    // One moment of the pet's bite (the jaws snap) or fire (a tick): the volume on the posed body at the pet's scale, the creatures in it
    // that the game counts as its enemies (creature_is_enemy: never a player, a pet or an egg), a hit each at the next World step through the game's
    // hit path (armour, the number, threat, a kill credited to the pet). The damage is its damage stat (creature_stats_get) times the attack's share.
    void pet_hits(PetWalker& w, KyubuCreature h, const KyubuCreatureInfo& info, const dragon::SteerState& ss, bool bite, const look::Offsets& offs) {
        if (!posed) return;
        namespace pt = dragon::pet;
        const float ps = w.scale;
        const attacks::Tuning ht = hits.at_scale(ps);
        KyubuCreatureStats stats = {};
        stats.size = sizeof stats;
        float base = m.creature_stats_get(h, &stats) == KY_OK ? stats.damage : 0.0f;
        if (!(base > 0.0f) || base > 1.0e7f) {
            if (!damage_warned) m.warn("draconix: creature_stats_get gave a damage of %.2f for the dragon pet: the pet's hits use 9", double(base));
            damage_warned = true;
            base = 9.0f;
        }
        const float yaw = ss.yaw;
        const kanimator::Solved s = poser.solve(bite ? "bite" : "flame", w.atk.ms, false, &offs, w.look.weight, ps);
        const float r = yaw * 0.017453292519943295f, fwd[3] = {-std::sin(r), std::cos(r), 0.0f};
        float jaw[3] = {0, 0, 0}, apex[3] = {0, 0, 0}, way[3] = {0, 1, 0};
        if (bite) {
            if (!poser.piece_centre(s, "jaw_m", yaw, jaw, ps)) return;
        } else {
            const int e = poser.has_fx ? poser.emitter("flame_core") : -1;
            if (e < 0) return;
            const kanimator::Affine f = poser.frame(s, poser.fx.emitters[size_t(e)].parent, poser.fx.emitters[size_t(e)].steps);
            const float along[3] = {f.r[0][1], f.r[1][1], f.r[2][1]};
            poser.point(f.t, yaw, apex, ps);
            dragon::pose::Poser::dir(along, yaw, way);
        }
        const std::vector<KyubuCreature> all = creatures(0);
        const float bite_r = pt::bite_hit_radius(ht.bite_radius, ps);   // the target keeps its size at any size of the pet
        int in = 0, refused = 0;
        for (const KyubuCreature vc : all) {
            KyubuCreatureInfo vi = {};
            if (m.creature_get(vc, vi) != KY_OK || vi.id == w.id || !(vi.hp > 0.0f) || vi.hostile_type == 0 || vi.hostile_type == 5) continue;
            const int64_t id = vi.id;
            bool egg = false;
            for (const EggWalker& e : egg_walkers)
                if (e.id == id) egg = true;
            if (egg) continue;
            float at[3];
            for (int i = 0; i < 3; ++i) at[i] = float(double(vi.pos[i] - info.pos[i]) / 65536.0);
            // The bite and the fire meet the target's hitbox (creature_state_get's box), not only its centre; a target whose box is unread keeps a box of kTargetHalf each way.
            float tbox[3] = {2.0f * pt::kTargetHalf, 2.0f * pt::kTargetHalf, 2.0f * pt::kTargetHalf};
            {
                KyubuCreatureState tst = {};
                tst.size = sizeof tst;
                if (m.creature_state_get(vc, &tst) == KY_OK && tst.box[0] > 0.0f && tst.box[1] > 0.0f && tst.box[2] > 0.0f)
                    for (int i = 0; i < 3; ++i) tbox[i] = tst.box[i];
            }
            const float sphere = bite_r - pt::kTargetHalf;   // the box has the target's width
            const bool touched = bite ? pt::bite_touches(jaw, sphere, at, tbox)
                                      : attacks::in_flame_box(ht, apex, way, at, tbox);
            if (!bite && id == w.tid)
                m.info("draconix: pet flame target %lld: centre %.2f %.2f %.2f from the pet, box %.2f %.2f %.2f -> %s", (long long)id, double(at[0]), double(at[1]), double(at[2]),
                       double(tbox[0]), double(tbox[1]), double(tbox[2]), touched ? "burnt" : "missed");
            if (bite && id == w.tid)
                m.info("draconix: pet bite target %lld: centre %.2f %.2f %.2f from the pet, box %.2f %.2f %.2f, %.2f from the jaw's sphere edge (sphere %.2f) -> %s", (long long)id,
                       double(at[0]), double(at[1]), double(at[2]), double(tbox[0]), double(tbox[1]), double(tbox[2]),
                       double(pt::bite_box_distance(jaw, at, tbox) - sphere), double(sphere), touched ? "touched" : "missed");
            if (!touched) continue;
            int32_t enemy = 0;
            if (m.creature_is_enemy(h, vc, &enemy) == KY_OK && !enemy) {
                ++refused;
                continue;
            }
            PendingHit ph;
            ph.attacker = h;
            ph.target = id;
            ph.hit.size = sizeof ph.hit;
            ph.hit.damage = base * pt::kDamageMultiplier * (bite ? pt::kBiteShare : pt::kFlameTickShare) * tuning.damage;
            ph.hit.stun_ms = bite ? pt::kBiteStunMs : 0;
            for (int i = 0; i < 3; ++i) ph.hit.knock[i] = bite ? fwd[i] * ht.bite_knock : 0.0f;
            if (bite) ph.hit.knock[2] = ht.bite_knock * pt::kBiteLiftShare;
            ph.hit.flags = bite ? 0u : KY_HIT_MAGIC;
            ph.what = bite ? "pet bite" : "pet flame";
            ph.n = bite ? w.bite_n : w.flame_n;
            ph.bite = bite ? w.bite_n : 0;
            if (pending_hits.size() < 256) pending_hits.push_back(ph);
            ++in;
        }
        if (bite)
            m.info("draconix: pet bite of %lld at %.0f ms: jaw %.2f %.2f %.2f from it, %d enemy(ies) in reach, %d refused (damage stat %.1f) (bite %u)", (long long)w.id,
                   double(w.atk.ms), double(jaw[0]), double(jaw[1]), double(jaw[2]), in, refused, double(base), w.bite_n);
        else if (in > 0 || w.flame_ticks++ % 4 == 0)
            m.info("draconix: pet flame of %lld at %.0f ms: from %.2f %.2f %.2f toward %.2f %.2f %.2f, %d enemy(ies) in the cone, %d refused (flame %u)", (long long)w.id,
                   double(w.atk.ms), double(apex[0]), double(apex[1]), double(apex[2]), double(way[0]), double(way[1]), double(way[2]), in, refused, w.flame_n);
    }
    bool damage_warned = false;

    static float pet_draft(const PetWalker& w) { return float(2.0 * w.lift) * dragon::pet::kSwimDraft; }

    // The ground as it is, with the water's surface found even when the column is read from under it.
    dragon::Ground wet_ground(double x, double y, float zfrom, int depth) const {
        dragon::Ground g = ground_at(x, y, zfrom, depth, true);
        if (!g.ok || !(g.water > 0.0f)) return g;
        float surface = g.top + g.water;
        for (int i = 0; i < 48; ++i, surface += 1.0f)
            if (block_kind(int64_t(std::floor(x)), int64_t(std::floor(y)), int64_t(std::floor(double(surface)))) != 2) break;
        g.water = surface - g.top;
        return g;
    }

    // The floor the pet's walk and flight see: in deep water its float line or the depth it is going to (swim.hpp).
    dragon::Ground pet_ground(const PetWalker& w, double x, double y, float zfrom, int depth) const {
        return dragon::pet::swim_floor(wet_ground(x, y, zfrom, depth), pet_draft(w), w.swim_level);
    }

    // Every tick, moving or not: in deep water it goes to the depth it wants (the feet `want`), out of it the walk's rules are the land's.
    void pet_swim(PetWalker& w, float want, float dt) {
        namespace pt = dragon::pet;
        dragon::SteerState& ss = w.walk.st;
        const float draft = pet_draft(w);
        const dragon::Ground g = wet_ground(w.walk.ox + double(ss.x), w.walk.oy + double(ss.y), dragon::shown_height(ss) + 1.0f, pt::kFlyScan);
        const bool in = pt::swimmable(g, draft) && dragon::shown_height(ss) <= g.top + g.water;
        if (in != w.swimming) {
            w.swimming = in;
            m.info("draconix: dragon pet %lld %s at %.1f (water %.1f to %.1f)", (long long)w.id, in ? "swims" : "is out of the water",
                   double(dragon::shown_height(ss)), double(g.top), double(g.top + g.water));
        }
        w.steer.max_step_rise = in ? draft + pt::kSwimClimb : dragon::SteerParams{}.max_step_rise;
        if (!in) {
            w.swim_level = pt::kAfloat;
            return;
        }
        w.swim_level = pt::dive_step(ss.h, std::min(want, g.top + g.water - draft), dt);
        const float floor = pt::swim_floor(g, draft, w.swim_level).top;
        dragon::stand_on(ss, floor);
        ss.z = floor;
    }

    // The last resort (pet.hpp strand_step): put down beside its owner. In water it floats there.
    void pet_put_down(PetWalker& w, const PlayerInfo& owner, float ox, float oy) {
        dragon::SteerState& ss = w.walk.st;
        KyubuCreatureInfo oi = {};
        float bx = ox, by = oy;
        if (m.creature_get(owner.h, oi) == KY_OK) dragon::pet::beside_owner(ox, oy, oi.body_yaw, bx, by);
        w.swim_level = dragon::pet::kAfloat;
        const dragon::Ground g = pet_ground(w, w.walk.ox + double(bx), w.walk.oy + double(by), float(double(owner.pos[2]) / 65536.0) + 3.0f, 40);
        if (!g.ok) return;
        m.info("draconix: dragon pet %lld put down beside its owner (was %.1f blocks off)", (long long)w.id,
               double(std::sqrt((ox - ss.x) * (ox - ss.x) + (oy - ss.y) * (oy - ss.y))));
        ss.x = bx;
        ss.y = by;
        ss.z = g.top;
        dragon::put_on(ss, g.top);
        ss.speed = 0.0f;
        ss.turn = 0.0f;
        ss.yaw = dragon::wrap180(dragon::yaw_to(ox - bx, oy - by));
        w.mover = move::Mover{};
        w.nav.stop();
        w.fly = dragon::pet::Flight{};
        w.strand = dragon::pet::Strand{};
    }

    // One tick of the pet's flight, if it has a reason to be in the air.
    void pet_flight(PetWalker& w, const PlayerInfo& owner, float ox, float oy, float dt) {
        namespace pt = dragon::pet;
        dragon::SteerState& ss = w.walk.st;
        w.just_landed = false;
        auto at = [this, &w](float x, float y, float zfrom) { return pet_ground(w, w.walk.ox + double(x), w.walk.oy + double(y), zfrom, pt::kFlyScan); };
        const float owner_z = float(double(owner.pos[2]) / 65536.0);
        bool climbing = false;
        KyubuCreatureState os = {};
        if (state_of(owner.h, os)) {
            const uint16_t toggles = uint16_t(((os.moves & KY_MOVE_CLIMBING) ? pt::kToggleClimb : 0) | ((os.moves & KY_MOVE_GLIDING) ? pt::kToggleGlide : 0));
            const uint32_t physics = ((os.contact & KY_CONTACT_GROUND) ? pt::kPhysicsGround : 0u) | ((os.contact & KY_CONTACT_WALL) ? pt::kPhysicsWall : 0u);
            climbing = pt::is_climbing(toggles, physics);
        }
        if (climbing != w.owner_climbing) {
            w.owner_climbing = climbing;
            m.info("draconix: dragon pet %lld: its owner %s", (long long)w.id, climbing ? "is on a wall" : "left the wall");
        }
        bool walk_ok = false;
        if (w.fly.on && !w.fly.rescue) {   // a rescue flight stays up: the walk it left had just failed, whatever the search says
            namespace pa = dragon::path;
            const dragon::Ground here = at(ss.x, ss.y, dragon::shown_height(ss) + 1.0f);
            const dragon::Ground there = at(ox, oy, owner_z + 1.0f);
            if (here.ok && there.ok) {
                auto column = [this, &w](int x, int y, float zfrom) { return pet_ground(w, double(x) + 0.5, double(y) + 0.5, zfrom, pa::kScanDepth); };
                const pa::Cell from{int(std::floor(w.walk.ox + double(ss.x))), int(std::floor(w.walk.oy + double(ss.y))), here.top};
                walk_ok = pa::walk_check(w.walk_check, from, int(std::floor(w.walk.ox + double(ox))), int(std::floor(w.walk.oy + double(oy))), there.top, pt::kGoalShort + w.follow_extra, dt, column,
                                         pet_rules(w));
            } else {
                w.walk_check.stop();
            }
        } else {
            w.walk_check.stop();
        }
        const pt::Sense se = pt::sense_at(ss, at, owner_z, ox, oy, w.nav.no_route, climbing, walk_ok, w.follow_extra);
        auto solid = [this](int x, int y, int z) {
            const int kind = block_kind(x, y, z);
            return pt::air::blocks_body(kind < 0 ? 1 : kind);   // an unloaded place is solid, as the game takes it
        };
        const pt::FlyOut out = pt::flight_tick(w.fly, ss, se, ox, oy, dt, at, solid, w.walk.ox, w.walk.oy);
        if (w.fly.on && w.fly.nav.found > 0) m.info("draconix: dragon pet %lld flies a way round (%u legs)", (long long)w.id, unsigned(w.fly.nav.found));
        if (out.took_off) {
            w.nav.stop();
            w.mover = move::Mover{};
            w.follow = pt::Follow{};
            m.info("draconix: dragon pet %lld takes off (%s)", (long long)w.id,
                   pt::hung(w.fly) ? "its owner climbs" : "no walk to its owner");
        }
        if (out.landed) {
            w.just_landed = true;
            w.mover = move::Mover{};
            w.mover.gait = move::Gait::Walk;   // it slows out of its flight's speed
            w.follow = pt::Follow{};
            w.nav.stop();
            m.info("draconix: dragon pet %lld lands", (long long)w.id);
        }
    }

    static dragon::path::Rules pet_rules(const PetWalker& w) {
        dragon::path::Rules r{w.steer.leg_height};
        if (w.swimming) r.rise = w.steer.max_step_rise;
        return r;
    }

    // One step of a pet's walk. A Goto is toward (goal_x, goal_y), absolute blocks, `reach` from which counts as there; goal_from is the height
    // the ground under that goal is looked for from. If the straight line is blocked it walks the route instead (path.hpp).
    void pet_walk(PetWalker& w, move::Order order, double goal_x, double goal_y, float goal_from, float reach, float dt) {
        namespace pa = dragon::path;
        dragon::SteerState& ss = w.walk.st;
        const bool going = order.kind == move::Order::Kind::Goto;
        if (going && w.swimming && order.gait == move::Gait::Gallop) {   // it swims at a walk
            const float arrive = order.arrive;
            order = dragon::pet::goto_order(false, order.gx, order.gy, w.scale);
            order.arrive = arrive;
        }
        if (going && !ss.falling) {
            auto column = [this, &w](int x, int y, float zfrom) { return pet_ground(w, double(x) + 0.5, double(y) + 0.5, zfrom, pa::kScanDepth); };
            const dragon::Ground under = pet_ground(w, goal_x, goal_y, goal_from + 1.0f, 30);
            const double x = w.walk.ox + double(ss.x), y = w.walk.oy + double(ss.y);
            double tx = goal_x, ty = goal_y;
            if (pa::nav_step(w.nav, x, y, ss.h, goal_x, goal_y, under.ok ? under.top : goal_from, reach, dt, column, pet_rules(w), tx, ty)) {
                const double dx = tx - x, dy = ty - y;
                const bool gallop = order.gait == move::Gait::Gallop && !w.swimming && dx * dx + dy * dy >= double(pa::kGallopFrom * pa::kGallopFrom);
                const float arrive = order.arrive;
                order = dragon::pet::goto_order(gallop, float(tx - w.walk.ox), float(ty - w.walk.oy), w.scale);
                order.arrive = arrive;
            }
        } else if (!going) {
            w.nav.stop();
        }
        struct Terrain {
            Draconix* self;
            const PetWalker* pet;
            float zfrom;
            dragon::Ground operator()(float x, float y) { return self->pet_ground(*pet, pet->walk.ox + double(x), pet->walk.oy + double(y), zfrom, 40); }
        } terrain{this, &w, ss.z + 3.0f};
        const dragon::SteerResult r = move::move_step(ss, w.mover, order, dt, terrain, w.steer, w.scale);
        if (going) pa::nav_after(w.nav, r == dragon::SteerResult::Blocked, dt);
    }

    // The pet while its owner rides it. The game puts a ridden pet under its owner (World::update, mode 106) and stops its own combat, so the
    // mod neither walks nor fights it: it ends what it was doing, follows the game's place, and tells the clients the walk or the gallop for the speed its
    // rider goes. Returns true for a tick it has handled. When the ride ends the walk is placed again from where the pet is.
    bool pet_ridden(PetWalker& w, KyubuCreature h, const KyubuCreatureInfo& info, const PlayerInfo& owner, double dt) {
        namespace pt = dragon::pet;
        KyubuCreatureState os = {};
        os.size = sizeof os;
        const bool riding = m.creature_state_get(owner.h, &os) == KY_OK && os.mode == pt::kModeRide;
        if (!riding) {
            if (w.riding) {
                w.riding = false;
                w.walk.placed = false;   // it walks on from where the game left it
                w.drop = true;
                w.drop_v = m.creature_state_get(owner.h, &os) == KY_OK ? -os.velocity[2] : 0.0f;
                w.mover = move::Mover{};
                w.follow = pt::Follow{};
                w.ride_clip = uint8_t(brain::Clip::Move);
                {
                    std::lock_guard<std::mutex> lock(ride_clip_mu);
                    std::erase_if(ride_clips, [&](const pt::RideClipMsg& c) { return c.pet == w.id; });
                }
                ++w.seq;
                m.info("draconix: dragon pet %lld: its owner got off after %.1f s", (long long)w.id, double(w.ride_s));
            }
            return false;
        }
        const double ox = double(owner.pos[0]) / 65536.0, oy = double(owner.pos[1]) / 65536.0;
        if (!w.riding) {
            w.riding = true;
            w.ride_s = 0.0f;
            w.ride_speed = 0.0f;
            w.ride_px = ox;
            w.ride_py = oy;
            if (w.atk.kind != pt::Kind::None) w.atk = pt::Attack{};
            w.fly = pt::Flight{};
            w.strand = pt::Strand{};
            w.mover = move::Mover{};
            w.follow = pt::Follow{};
            w.nav.stop();
            w.pause_s = 0.0f;
            w.hatch_s = 0.0f;
            w.shown_fast = false;
            ++w.seq;
            m.info("draconix: dragon pet %lld: its owner rides it (level %d, scale %.4f, box height %.2f)", (long long)w.id, info.level, double(w.scale), 2.0 * w.lift);
        }
        w.ride_s += float(dt);
        w.cd.tick(float(dt));
        w.ride_speed = pt::ride_speed_step(w.ride_speed, float(ox - w.ride_px), float(oy - w.ride_py), float(dt));
        w.ride_px = ox;
        w.ride_py = oy;
        m.creature_set_yaw(h, owner_body_yaw(owner.h));
        pet_regen(w, h, info, dt);
        uint8_t flight_clip = uint8_t(brain::Clip::Move);
        {
            std::lock_guard<std::mutex> lock(ride_clip_mu);
            for (const pt::RideClipMsg& c : ride_clips)
                if (c.pet == w.id && c.rider == w.owner) flight_clip = c.clip;
        }
        if (flight_clip != w.ride_clip) {
            w.ride_clip = flight_clip;
            ++w.seq;   // a clip the rider's flight started plays from its start on every client
            m.info("draconix: dragon pet %lld ridden: flight clip %s", (long long)w.id, brain::clip_name(brain::Clip(flight_clip)));
        }
        const bool in_flight_clip = flight_clip != uint8_t(brain::Clip::Move);
        const move::Pick pk = in_flight_clip ? move::Pick{} : pt::ride_pick(w.ride_speed, w.scale, w.shown_fast);
        state::StateMsg msg = {};
        msg.id = w.id;
        msg.color = w.colour;
        msg.rate = 1.0f;
        msg.seq = w.seq;
        msg.bites = w.bites;
        msg.target = 0;   // ridden: it looks where it goes
        msg.clip = flight_clip;
        msg.gait = uint8_t(pk.gait);
        msg.variant = 0;
        pet_tell(w, msg, float(dt));
        if (!in_flight_clip && int(pk.gait) != w.logged_gait) {
            w.logged_gait = int(pk.gait);
            static const char* const gait_names[4] = {"stand", "walk", "gallop", "back"};
            m.info("draconix: dragon pet %lld ridden: gait %s at %.2f blocks a second", (long long)w.id, gait_names[int(pk.gait) & 3], double(w.ride_speed));
        }
        return true;
    }

    // The rider's client says which clip its flight calls for (any thread). The pet's tick takes it; only the owner's message counts there.
    std::mutex ride_clip_mu;
    std::vector<dragon::pet::RideClipMsg> ride_clips;
    static void KYUBU_CALL on_ride_clip(uint32_t, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        dragon::pet::RideClipMsg msg = {};
        if (len < sizeof msg) return;
        std::memcpy(&msg, data, sizeof msg);
        if (!dragon::pet::ride_clip_ok(msg.clip)) return;
        std::lock_guard<std::mutex> lock(self->ride_clip_mu);
        for (dragon::pet::RideClipMsg& c : self->ride_clips)
            if (c.pet == msg.pet) {
                c = msg;
                return;
            }
        if (self->ride_clips.size() < 64) self->ride_clips.push_back(msg);
    }

    float owner_body_yaw(KyubuCreature c) const {
        KyubuCreatureInfo i = {};
        i.size = sizeof i;
        return m.creature_get(c, i) == KY_OK ? i.body_yaw : 0.0f;
    }

    // The state for the clients, on a change and four times a second.
    void pet_tell(PetWalker& w, const state::StateMsg& msg, float dt) {
        w.since_told += dt;
        if (!w.told_any || state::changed(w.told, msg) || w.since_told >= state::kResendS) {
            m.send(dragon::pet::kChannel, KY_CONN_ALL_CLIENTS, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&msg), sizeof msg));
            w.told = msg;
            w.told_any = true;
            w.since_told = 0.0f;
        }
    }

    // Whether a pet goes for the creature `tid` the game's combat AI names. A dragon that is not engaged (asleep, waking, going home) cannot be
    // hurt, so the pet leaves it be until the dragon is awake and fighting: it does not wake it by attacking, and no damage number shows.
    bool pet_may_fight(PetWalker& pw, int64_t tid) {
        for (const Walker& w : walkers)
            if (w.game_id == tid) {
                if (w.brain.state == brain::State::Engaged) return true;
                if (pw.rested_tid != tid) {   // once for each such target
                    pw.rested_tid = tid;
                    m.info("draconix: dragon pet %lld leaves dragon %lld be: it is %s", (long long)pw.id, (long long)tid, brain::state_name(w.brain.state));
                }
                return false;
            }
        return true;
    }

    void pet_tick(double dt) {
        for (size_t i = 0; i < pet_walkers.size();) {
            PetWalker& w = pet_walkers[i];
            KyubuCreature h = 0;
            KyubuCreatureInfo info = {};
            if (m.creature_find(w.id, h) != KY_OK || m.creature_get(h, info) != KY_OK) {   // unequipped, or its World is gone
                m.info("draconix: dragon pet %lld gone", (long long)w.id);
                pet_walkers.erase(pet_walkers.begin() + long(i));
                continue;
            }
            if (info.entity_type != dragon::kEntityTypeDragon) {
                pet_release(i, h);
                continue;
            }
            ++i;
            if (!(info.hp > 0.0f)) {   // dead: the game brings it back at the owner's place after 20 s; it is placed again then
                w.regen_on = false;
                w.hatch_s = 0.0f;
                w.walk.placed = false;
                w.drop = false;
                w.mover = move::Mover{};
                w.follow = dragon::pet::Follow{};
                w.nav.stop();
                w.fly = dragon::pet::Flight{};
                w.strand = dragon::pet::Strand{};
                continue;
            }
            if (info.level > 0) {
                pet_size(w, h, info.level);   // its size follows its level
                w.follow_extra = dragon::pet::follow_extra(info.level);
            }
            const double lift = w.lift;
            const PlayerInfo* owner = nullptr;
            for (const PlayerInfo& p : players)
                if (p.id == w.owner) owner = &p;
            if (!owner && std::find(player_ids.begin(), player_ids.end(), w.owner) != player_ids.end()) {
                // its owner is in the World but dead (the players list holds the living): a pet dies with its owner, as the game's own do.
                // The game brings it back with them (the dead branch above places it again then).
                const KyubuResult r = set_hp(h, 0.0f);
                m.info("draconix: dragon pet %lld: its owner %lld died, so does the pet -> %d", (long long)w.id, (long long)w.owner, int(r));
                w.regen_on = false;
                w.walk.placed = false;
                w.atk = dragon::pet::Attack{};
                ++w.seq;
                continue;
            }
            if (!owner) {   // its owner left the server: the game keeps the pet (pets never despawn) and gives it back when that player returns
                if (!w.owner_away) m.info("draconix: dragon pet %lld: its owner %lld is not in the World; it waits", (long long)w.id, (long long)w.owner);
                w.owner_away = true;
                continue;
            }
            if (w.owner_away) {
                w.owner_away = false;
                w.walk.placed = false;   // it walks on from where it waited
                m.info("draconix: dragon pet %lld: its owner %lld is back", (long long)w.id, (long long)w.owner);
            }
            if (pet_ridden(w, h, info, *owner, dt)) {   // its owner rides it: the game keeps it under them
                w.look = look::State{};   // the head faces forward during a ride
                w.look.weight = 1.0f;
                w.look_owner = false;
                continue;
            }
            auto ground = [this, &w](double x, double y, float zfrom, int depth) { return pet_ground(w, x, y, zfrom, depth); };
            if (!w.walk.placed) {
                w.swim_level = dragon::pet::kAfloat;
                const float cz = float(double(info.pos[2]) / 65536.0);
                const float feet = cz - float(lift);
                const double px = double(info.pos[0]) / 65536.0, py = double(info.pos[1]) / 65536.0;
                const double wx = double(owner->pos[0]) / 65536.0, wy = double(owner->pos[1]) / 65536.0, wz = double(owner->pos[2]) / 65536.0;
                const int64_t wzb = floor_block(owner->pos[2]);
                // On world entry the owner is at height 0, inside the terrain, until the game puts it on the surface: nothing is ground yet.
                if (!dragon::pet::open_kind(block_kind(int64_t(std::floor(wx)), int64_t(std::floor(wy)), wzb))) {
                    if (!w.waits_owner) m.info("draconix: dragon pet %lld waits for its owner to be in the open (at %.1f %.1f %.1f)", (long long)w.id, wx, wy, wz);
                    w.waits_owner = true;
                    continue;
                }
                w.waits_owner = false;
                const int start_kind = block_kind(int64_t(std::floor(px)), int64_t(std::floor(py)), floor_block(int64_t(double(cz + 30.0f) * 65536.0)));
                // inside terrain (a den's roof over the scan, or the pet's own block in rock): its place is no use, wherever its owner is
                const int here_kind = block_kind(int64_t(std::floor(px)), int64_t(std::floor(py)), floor_block(info.pos[2]));
                bool lost = !(w.hatch_s > 0.0f) && (dragon::pet::own_place_lost(start_kind, float(px - wx), float(py - wy), cz - float(wz)) ||
                                                    dragon::pet::own_place_buried(here_kind, cz - float(wz)));
                double sx = px, sy = py;
                // beside its owner, or at their own column where that is inside a wall
                auto beside = [&]() {
                    KyubuCreatureInfo oi = {};
                    float bx = 0.0f, by = 0.0f;
                    if (m.creature_get(owner->h, oi) == KY_OK) dragon::pet::beside_owner(0.0f, 0.0f, oi.body_yaw, bx, by);
                    sx = wx + double(bx);
                    sy = wy + double(by);
                    if (!dragon::pet::open_kind(block_kind(int64_t(std::floor(sx)), int64_t(std::floor(sy)), wzb))) {
                        sx = wx;
                        sy = wy;
                    }
                    w.drop = false;
                };
                if (lost) beside();
                // The ground scan starts 30 over the pet, to find the surface for a pet that is low in the terrain. In the open air of a den's cave
                // (the pet is where its owner is, under the hill) that scan began in the hill's rock and found the hill's top: the pet stood
                // over the den, out of sight. From an open place the floor under it is the one to take.
                const float scan_from = dragon::pet::open_kind(here_kind) ? cz + 3.0f : cz + 30.0f;
                dragon::Ground g = lost     ? pet_ground(w, sx, sy, float(wz), dragon::pet::kFlyScan)
                                   : w.drop ? pet_ground(w, px, py, feet + 1.0f, 512)
                                            : dragon::pet::swim_floor(ground_at(px, py, scan_from, 70), pet_draft(w), dragon::pet::kAfloat);
                if (!lost && !(w.hatch_s > 0.0f) && g.ok && std::fabs(g.top - float(wz)) > dragon::pet::kBuriedAbove) {   // still far from its owner's height: over the roof or under the floor
                    lost = true;
                    beside();
                    g = pet_ground(w, sx, sy, float(wz), dragon::pet::kFlyScan);
                }
                if (!g.ok) continue;   // its zone is still loading
                if (lost) {
                    const int64_t at[3] = {int64_t(sx * 65536.0), int64_t(sy * 65536.0), owner->pos[2]};
                    w.walk.place(at, info.body_yaw, false, ground);
                    w.walk.st.z = g.top;
                    dragon::put_on(w.walk.st, g.top);
                } else {
                    w.walk.place(info.pos, info.body_yaw, true, ground, scan_from - cz);
                }
                if (w.drop) {
                    w.drop = false;
                    w.walk.st.z = g.top;
                    dragon::drop_from(w.walk.st, g.top, feet, w.drop_v);
                    w.dropping = w.walk.st.falling;
                    if (w.dropping) m.info("draconix: dragon pet %lld falls from %.1f to the ground at %.1f", (long long)w.id, double(feet), double(g.top));
                }
                m.info("draconix: dragon pet %lld walks from %.1f %.1f, ground %.1f%s", (long long)w.id, sx, sy, double(g.top), lost ? " (beside its owner)" : "");
            }
            dragon::SteerState& ss = w.walk.st;
            if (w.dropping && !ss.falling) {
                w.dropping = false;
                m.info("draconix: dragon pet %lld is down from its drop, ground %.1f", (long long)w.id, double(ss.h));
            }
            w.hnd = h;
            const float ox = float(double(owner->pos[0]) / 65536.0 - w.walk.ox), oy = float(double(owner->pos[1]) / 65536.0 - w.walk.oy);
            const float odist = std::sqrt((ox - ss.x) * (ox - ss.x) + (oy - ss.y) * (oy - ss.y));
            const float dtf = float(dt);
            namespace pt = dragon::pet;
            const pt::FightParams& fp = w.fp;
            // the target the game's combat AI names for it (what its owner has hit most), while its owner is near
            w.cd.tick(dtf);
            if (w.pause_s > 0.0f) w.pause_s -= dtf;
            const bool hatching = w.hatch_s > 0.0f;
            if (hatching && (w.hatch_s -= dtf) <= 0.0f) m.info("draconix: dragon pet %lld is awake: it moves from now on", (long long)w.id);
            KyubuCreatureInfo ti = {};
            float tx = 0.0f, ty = 0.0f;
            bool have_target = false;
            float target_feet = 0.0f;
            if (!hatching && !w.fly.on && w.pause_s <= 0.0f && odist <= pt::kFightLeash) {
                KyubuCreature tc = 0;
                int64_t tid = 0;
                if (m.creature_combat_target(h, &tid) == KY_OK && tid != 0 && m.creature_find(tid, tc) == KY_OK && m.creature_get(tc, ti) == KY_OK && ti.hp > 0.0f &&
                    pet_may_fight(w, tid)) {
                    have_target = true;
                    w.tid = tid;
                    tx = float(double(ti.pos[0]) / 65536.0 - w.walk.ox);
                    ty = float(double(ti.pos[1]) / 65536.0 - w.walk.oy);
                    KyubuCreatureState tst = {};
                    tst.size = sizeof tst;
                    const float half = m.creature_state_get(tc, &tst) == KY_OK && tst.box[2] > 0.0f ? tst.box[2] * 0.5f : pt::kTargetHalf;
                    target_feet = float(double(ti.pos[2]) / 65536.0) - half;
                }
            }
            pt::Kind kind = w.atk.kind;
            if (kind != pt::Kind::None && !have_target) {   // its target is gone (dead, out of range, its owner left): the clip ends
                m.info("draconix: dragon pet %lld: its target is gone, the %s ends at %.0f ms", (long long)w.id, kind == pt::Kind::Bite ? "bite" : "flame", double(w.atk.ms));
                pt::cool(w.cd, kind, fp);
                w.atk = pt::Attack{};
                ++w.seq;
                kind = pt::Kind::None;
            }
            pt::Moment mo;
            bool held = false;       // an attack holds it where it stands
            bool moving = false;     // the fight orders its walk
            move::Order order;
            if (kind != pt::Kind::None) {
                mo = pt::advance(w.atk, dtf, fight_clips, fp.bite_rate);
                if (mo.turning) ss.yaw = pt::turn_to(ss.yaw, dragon::yaw_to(tx - ss.x, ty - ss.y), kind == pt::Kind::Bite ? fp.bite_turn : fp.flame_turn, dtf);
                held = true;
            } else if (have_target) {
                pt::Choice ch = pt::choose(fp, w.cd, info.level, ss.x, ss.y, ss.yaw, ss.speed, tx, ty);
                if (w.swimming && ch.what != pt::Do::Follow && ch.what != pt::Do::Approach) {   // in reach on the map, not yet at its depth: it gets there first
                    const dragon::Ground g = wet_ground(w.walk.ox + double(ss.x), w.walk.oy + double(ss.y), dragon::shown_height(ss) + 1.0f, pt::kFlyScan);
                    if (g.ok && std::fabs(dragon::shown_height(ss) - std::max(g.top, std::min(g.top + g.water - pet_draft(w), target_feet))) > pt::kSwimLevel) {
                        ch.what = pt::Do::Approach;
                        ch.gx = ss.x;
                        ch.gy = ss.y;
                    }
                }
                if (ch.what == pt::Do::Bite || ch.what == pt::Do::Flame) {
                    kind = ch.what == pt::Do::Bite ? pt::Kind::Bite : pt::Kind::Flame;
                    pt::start(w.atk, kind);
                    ++w.seq;
                    if (kind == pt::Kind::Bite) ++w.bite_n;
                    else ++w.flame_n;
                    w.engage_s = 0.0f;
                    held = true;
                    m.info("draconix: dragon pet %lld starts a %s on %lld (level %d): %.2f blocks off, %.0f degrees off its line (%s %u)", (long long)w.id,
                           kind == pt::Kind::Bite ? "bite" : "flame", (long long)w.tid, info.level,
                           double(std::sqrt((tx - ss.x) * (tx - ss.x) + (ty - ss.y) * (ty - ss.y))),
                           double(dragon::wrap180(dragon::yaw_to(tx - ss.x, ty - ss.y) - ss.yaw)), kind == pt::Kind::Bite ? "bite" : "flame",
                           kind == pt::Kind::Bite ? w.bite_n : w.flame_n);
                } else if (ch.what == pt::Do::Approach) {
                    const float gd = std::sqrt((ch.gx - ss.x) * (ch.gx - ss.x) + (ch.gy - ss.y) * (ch.gy - ss.y));
                    const bool gallop = gd > pt::kGallopBeyond || (w.mover.gait == move::Gait::Gallop && gd > pt::kGallopUntil);
                    order = pt::goto_order(gallop, ch.gx, ch.gy, w.scale);
                    moving = true;
                    if ((w.engage_s += dtf) >= fp.give_up_s) {
                        m.info("draconix: dragon pet %lld cannot get to its target %lld in %.0f s: it follows its owner for %.0f s", (long long)w.id, (long long)w.tid,
                               double(fp.give_up_s), double(fp.pause_s));
                        w.engage_s = 0.0f;
                        w.pause_s = fp.pause_s;
                        moving = false;
                    }
                } else if (ch.what == pt::Do::Face) {
                    order.kind = move::Order::Kind::Face;
                    order.gx = ch.gx;
                    order.gy = ch.gy;
                    order.face_rate = fp.bite_turn;
                    moving = true;
                    w.engage_s = 0.0f;
                }
            }
            const bool fighting = held || moving;
            if (!fighting) w.engage_s = 0.0f;
            // the game's regeneration runs only while the pet has no target (and not without its owner), as CombatBehavior ahead of it ends the tick
            if (pt::regen_runs(have_target, w.pause_s)) pet_regen(w, h, info, dt);
            else w.regen_on = false;
            const bool cut_off = pt::strand_step(w.strand, ss.x, ss.y, dragon::shown_height(ss), ox, oy, float(double(owner->pos[2]) / 65536.0) - pt::kOwnerHalf, hatching || fighting, dtf);
            if (hatching) {
                ss.speed = 0.0f;
                ss.turn = 0.0f;
                w.mover = move::Mover{};
                w.follow = pt::Follow{};
                w.nav.stop();
            } else if (held) {
                ss.speed = 0.0f;   // an attack stands: it stops at its start
                ss.turn = 0.0f;
                w.mover = move::Mover{};
                w.follow = pt::Follow{};
                w.nav.stop();
                const char* aclip = kind == pt::Kind::Bite ? "bite" : "flame";
                const look::Offsets offs = look_step(w.look, info.pos, ss.yaw, aclip, w.atk.ms, ti.pos, dtf, w.scale);
                if (mo.bite_hit || mo.flame_tick) pet_hits(w, h, info, ss, kind == pt::Kind::Bite, offs);
                if (mo.done) {
                    pt::cool(w.cd, kind, fp);   // the cooldown runs from the end of the clip, as the boss's does (the flame clip is longer than its cooldown)
                    ++w.seq;   // the clip is over: the walk clips go on
                    m.info("draconix: dragon pet %lld: the %s is over", (long long)w.id, aclip);
                }
            } else if (cut_off) {
                pet_put_down(w, *owner, ox, oy);
            } else if (w.fly.on) {
                pet_flight(w, *owner, ox, oy, dtf);
            } else if (moving) {
                w.follow = pt::Follow{};
                pet_walk(w, order, double(ti.pos[0]) / 65536.0, double(ti.pos[1]) / 65536.0, float(double(ti.pos[2]) / 65536.0), 2.0f, dtf);
            } else {
                const dragon::pet::Decision dec = dragon::pet::follow_step(w.follow, ss.x, ss.y, ox, oy, float(dt), w.scale, ss.speed, w.follow_extra);
                if (dec.stuck && pt::start_rescue(w.fly, ss)) {
                    w.nav.stop();
                    w.mover = move::Mover{};
                    w.follow = pt::Follow{};
                    m.info("draconix: dragon pet %lld takes off (its walk got nowhere)", (long long)w.id);
                }
                pet_flight(w, *owner, ox, oy, dtf);
                if (!w.fly.on && !w.just_landed)
                    pet_walk(w, dec.order, double(owner->pos[0]) / 65536.0, double(owner->pos[1]) / 65536.0, float(double(owner->pos[2]) / 65536.0),
                             pt::kGoalShort + w.follow_extra, dtf);
            }
            // in water it goes to its target's depth, else to its owner's; at the surface it floats
            if (!w.fly.on) pet_swim(w, have_target ? target_feet : float(double(owner->pos[2]) / 65536.0) - pt::kOwnerHalf, dtf);
            else w.swimming = false;
            dragon::fade_step(ss, dtf);
            const int64_t pos[3] = {int64_t((w.walk.ox + double(ss.x)) * 65536.0), int64_t((w.walk.oy + double(ss.y)) * 65536.0),
                                    int64_t((double(dragon::shown_height(ss)) + lift) * 65536.0)};
            m.creature_teleport(h, pos);
            m.creature_set_yaw(h, ss.yaw);
            // what it looks at: its enemy, else its owner when close. The server runs the same spring as the clients, so an attack starts from the head's real place.
            w.look_owner = !hatching && look::owner_near(w.look_owner, odist, float(double(owner->pos[2] - info.pos[2]) / 65536.0), w.follow_extra);
            const int64_t look_id = have_target ? w.tid : w.look_owner ? w.owner : 0;
            if (!held) look_step(w.look, pos, ss.yaw, "idle", 0.0f, have_target ? ti.pos : w.look_owner ? owner->pos : nullptr, dtf, w.scale);
            // the state for the clients, on a change and four times a second: an attack's clip and its time, else the walk's pick
            const move::Pick pk = pt::shown_pick(move::pick_of(ss, w.mover, w.scale), ss.speed, w.scale, w.shown_fast, w.mover.braking);
            state::StateMsg msg = {};
            msg.id = w.id;
            msg.color = w.colour;
            msg.rate = 1.0f;
            msg.seq = w.seq;
            msg.bites = w.bites;
            if (w.atk.kind != pt::Kind::None) {
                msg.target = w.tid;
                msg.clip = uint8_t(w.atk.kind == pt::Kind::Bite ? brain::Clip::Bite : brain::Clip::Flame);
                msg.attack = uint8_t(w.atk.kind == pt::Kind::Bite ? brain::Attack::Bite : brain::Attack::Flame);
                msg.clip_ms = w.atk.ms;
                if (w.atk.kind == pt::Kind::Bite) msg.rate = fp.bite_rate;
                msg.flags = mo.flame_on ? uint8_t(state::kFlameOn) : uint8_t(0);
                msg.sub = uint8_t(brain::Sub::Attacking);
            } else if (w.fly.on && w.fly.legs_down) {   // about to touch down: the standing clip fades in, so its feet reach the ground as it lands
                msg.target = look_id;
                msg.clip = uint8_t(brain::Clip::Move);
                msg.gait = uint8_t(move::Gait::Stand);
                msg.variant = 0;
            } else if (w.fly.on) {
                msg.target = look_id;
                msg.clip = uint8_t(w.fly.show_fly ? brain::Clip::Fly : brain::Clip::Hover);
            } else {
                msg.target = look_id;
                msg.clip = uint8_t(brain::Clip::Move);
                msg.gait = uint8_t(pk.gait);
                msg.variant = pk.variant;
            }
            pet_tell(w, msg, float(dt));
            if (int(pk.gait) != w.logged_gait) {
                w.logged_gait = int(pk.gait);
                static const char* const gait_names[4] = {"stand", "walk", "gallop", "back"};
                m.info("draconix: dragon pet %lld gait %s: %.1f blocks from its owner, speed %.2f", (long long)w.id, gait_names[int(pk.gait) & 3],
                       double(std::sqrt((ox - ss.x) * (ox - ss.x) + (oy - ss.y) * (oy - ss.y))), double(ss.speed));
            }
        }
    }

    void egg_send(uint8_t what, const EggWalker& e, uint32_t to, bool mine) {
        dragon::egg::EggMsg msg = {};
        msg.id = e.id;
        msg.variant = e.variant;
        msg.what = what;
        msg.mine = mine ? 1 : 0;
        msg.hits = uint16_t(e.counter.hits);
        m.send(dragon::egg::kStateChannel, to, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&msg), sizeof msg));
    }

    bool place_egg(const dragon::egg::PlaceMsg& req, int64_t connection) {
        if (!posed) {   // the egg hatches a pet that fights with the body's clips: no body, no egg
            m.error("draconix: no egg placed: the body was not loaded (%s)", poser.error.c_str());
            return false;
        }
        KyubuSpawn s = {};
        s.entity_type = dragon::egg::kEntityType;
        s.hostile_type = dragon::egg::kHostileType;
        s.behavior = KY_SPAWN_STILL;
        s.level = 1;
        for (int i = 0; i < 3; ++i) s.pos[i] = req.pos[i];
        s.pos[2] += int64_t((dragon::egg::kBox[2] * 0.5f + 0.05f) * 65536.0f);   // the creature's place is the middle of its box: the shell stands on req.pos
        s.body_yaw = req.yaw;
        KyubuCreature c = 0;
        KyubuResult r = m.creature_spawn(s, c);
        KyubuResult fr = KY_OK, br = KY_OK;
        if (r == KY_OK) fr = m.creature_set_flags(c, KY_CREATURE_UNSTOPPABLE);
        if (r == KY_OK) br = m.creature_box_set(c, dragon::egg::kBox);
        m.info("draconix: place %s egg at %.1f %.1f %.1f -> spawn %d flags %d box %d", req.variant ? "black" : "red", double(s.pos[0]) / 65536.0,
               double(s.pos[1]) / 65536.0, double(s.pos[2]) / 65536.0, int(r), int(fr), int(br));
        if (r != KY_OK) return false;
        EggWalker e;
        e.h = c;
        e.reply_to = connection;
        e.variant = req.variant ? 1 : 0;
        egg_walkers.push_back(e);
        return true;
    }

    static void KYUBU_CALL on_egg_place(uint32_t connection, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        dragon::egg::PlaceMsg req = {};
        if (len < sizeof req) return;
        std::memcpy(&req, data, sizeof req);
        if (self->place_egg(req, int64_t(connection))) return;
        dragon::egg::EggMsg msg = {};
        msg.what = dragon::egg::Refused;
        msg.variant = req.variant ? 1 : 0;
        msg.mine = 1;
        self->m.send(dragon::egg::kStateChannel, connection, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&msg), sizeof msg));
    }

    // Every tick (server side): the eggs' hp and hits.
    void egg_tick(double dt) {
        for (size_t i = 0; i < hatches.size();) {
            if ((hatches[i].ttl -= dt) > 0.0) {
                ++i;
                continue;
            }
            m.warn("draconix: no companion was built for the hatch of player %lld", (long long)hatches[i].breaker);
            hatches.erase(hatches.begin() + long(i));
        }
        for (size_t i = 0; i < egg_walkers.size();) {
            EggWalker& e = egg_walkers[i];
            KyubuCreatureInfo info = {};
            const KyubuResult gr = m.creature_get(e.h, info);
            if (gr == KY_E_GONE) {
                m.info("draconix: egg %lld gone (%s)", (long long)e.id, e.counter.broken ? "broken" : "left the world unbroken");
                egg_walkers.erase(egg_walkers.begin() + long(i));
                continue;
            }
            KyubuCreature in_map = 0;
            if (gr != KY_OK || m.creature_find(info.id, in_map) != KY_OK) {   // not in the map yet
                ++i;
                continue;
            }
            if (!e.known) {
                const float mul = info.hp_multiplier;
                const float hp2 = info.hp * dragon::egg::kHpMultiplier;
                if (mul > 0.0f && mul < 1e6f && m.creature_hp_multiplier_set(e.h, mul * dragon::egg::kHpMultiplier) == KY_OK && set_hp(e.h, hp2) == KY_OK) {
                    e.full = hp2;
                } else {
                    m.warn("draconix: egg %lld hp not raised: multiplier %.2f, hp %.1f", (long long)info.id, double(mul), double(info.hp));
                    e.full = info.hp;
                }
                e.id = info.id;
                e.counter.full = e.full;
                e.known = true;
                e.threat = read_threat(e.h);
                // a joined player's connection is its creature id + 1 (2 and up); in single-player (connection 1) the only player is the nearest.
                // Of two players side by side the nearest one need not be the one who placed it, so the connection decides.
                e.placer = e.reply_to >= 2 ? e.reply_to - 1 : nearest_player_id(info.pos);
                m.info("draconix: egg %lld in the map, hp %.1f", (long long)e.id, double(e.full));
                if (e.reply_to >= 0) egg_send(dragon::egg::Placed, e, uint32_t(e.reply_to), true);
                egg_send(dragon::egg::Placed, e, KY_CONN_ALL_CLIENTS, false);   // the placer's client ignores the second telling
                ++i;
                continue;
            }
            if (e.dying) {
                if ((e.kill_in -= dt) <= 0.0) {
                    set_hp(e.h, 0.0f);
                    m.info("draconix: egg %lld broken, hp 0", (long long)e.id);
                    e.dying = false;   // the creature goes in a moment; nothing else to do
                } else {
                    set_hp(e.h, e.full);
                }
                ++i;
                continue;
            }
            const dragon::egg::Counter::Step st = e.counter.step(info.hp, tuning.egg_hits);
            const std::vector<dragon::egg::ThreatEntry> threat_now = read_threat(e.h);
            if (st != dragon::egg::Counter::Step::None) {
                set_hp(e.h, e.full);
                m.info("draconix: egg %lld hit %d of %d (hp %.1f -> %.1f)", (long long)e.id, e.counter.hits, tuning.egg_hits, double(info.hp), double(e.full));
                if (st == dragon::egg::Counter::Step::Hit) {
                    egg_send(dragon::egg::Hit, e, KY_CONN_ALL_CLIENTS, false);
                } else {
                    egg_send(dragon::egg::Broken, e, KY_CONN_ALL_CLIENTS, false);
                    egg_hatched(e, info, threat_now);
                    e.dying = true;
                    e.kill_in = dragon::egg::kKillDelayS;
                }
            }
            e.threat = threat_now;
            ++i;
        }
    }

    // ---- client side of the egg. The channel's news is queued and handled in frame.begin (the game calls need the game thread).
    std::mutex egg_mu;
    std::vector<dragon::egg::EggMsg> egg_inbox;
    struct ClientEgg {
        int64_t id = 0;
        uint8_t variant = 0;
        bool mine = false;
        bool broken = false;
        int attach_frames = 0;
        bool attached = false;
        dragon::egg::WobbleClock clock;
    };
    std::vector<ClientEgg> client_eggs;
    dragon::egg::Out eggs_out;     // the eggs of this player not broken yet
    int egg_placing = 0;           // orders sent, not yet answered
    int egg_placing_frames = 0;
    KyubuBody egg_body[2] = {0, 0};
    uint32_t egg_body_slot[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
    EmFlakesApi* flakes = nullptr;
    bool flakes_asked = false;
    dragon::egg::Book egg_book;    // the eggs owed back, by character name (kept in the mod's data folder)
    bool egg_book_loaded = false;
    bool egg_book_given = false;   // this world: the eggs owed to the character were given
    std::string egg_player_name;

    static void KYUBU_CALL on_egg_state(uint32_t, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        dragon::egg::EggMsg msg = {};
        if (len < sizeof msg) return;
        std::memcpy(&msg, data, sizeof msg);
        std::lock_guard<std::mutex> lock(self->egg_mu);
        if (self->egg_inbox.size() < 256) self->egg_inbox.push_back(msg);
    }

    // ---- the hatch, client side. The server told that an egg broke and whose pet it is: the breaker's client equips the pet item (the
    // game's World step builds the companion), and every client puts the dragon body on the companion that appears where the egg stood and
    // plays `hatch` on it once, then the idle.
    std::vector<dragon::egg::HatchMsg> hatch_inbox;
    struct ClientHatch {
        dragon::egg::HatchMsg msg = {};
        int frames = 0;
        int64_t pet = 0;   // the companion's id once it is seen and its body is on
    };
    std::vector<ClientHatch> client_hatches;
    int hatch_clip_ms = 0;   // the `hatch` clip's length, read from its file

    static void KYUBU_CALL on_egg_hatch(uint32_t, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        dragon::egg::HatchMsg msg = {};
        if (len < sizeof msg) return;
        std::memcpy(&msg, data, sizeof msg);
        std::lock_guard<std::mutex> lock(self->egg_mu);
        if (self->hatch_inbox.size() < 64) self->hatch_inbox.push_back(msg);
    }

    int64_t local_player_id() const {
        KyubuCreature p = 0;
        KyubuCreatureInfo info = {};
        return m.creature_player(p) == KY_OK && m.creature_get(p, info) == KY_OK ? info.id : 0;
    }

    // `dragon ground <label> <count>`: waits until this client's World holds that many dragon eggs on the ground within kGroundReach
    // blocks of the player, then logs "ground <label>: <n> dragon egg(s) ...", or after kGroundWaitS what it holds. It shows that a
    // dropped egg reached a client and that a pickup took it away for every client. The ground items are cube::Zone+0x30, a vector of
    // 0x148-byte records: the cube::ItemData at +0 (type +0, sub_type +1), the position (three int64, world units) at +0x118
    // (cube::World::dropItem 0x59AEB0 builds one and appends it). Read on the game thread, once a frame.
    static constexpr double kGroundReach = 32.0, kGroundWaitS = 60.0;
    std::string ground_label;
    int ground_want = -1;
    double ground_wait_s = 0.0;

    // The dragon eggs within kGroundReach blocks of `pos` in this client's World, and the nearest one's distance (-1 for none).
    int ground_eggs(const int64_t* pos, double& nearest) const {
        nearest = -1.0;
        if (!ctrl_addr) return 0;
        uint32_t ctrl = 0;
        std::memcpy(&ctrl, reinterpret_cast<void*>(ctrl_addr), sizeof ctrl);
        if (!ctrl) return 0;
        const uintptr_t world = uintptr_t(ctrl) + 0x2E4;
        constexpr uintptr_t kRegions = 0xBC, kRegionZones = 0x10018, kZoneItems = 0x30, kItemSize = 0x148, kItemPos = 0x118;
        const int64_t zx0 = pos[0] >> 24, zy0 = pos[1] >> 24;
        int n = 0;
        for (int64_t zx = zx0 - 1; zx <= zx0 + 1; ++zx)
            for (int64_t zy = zy0 - 1; zy <= zy0 + 1; ++zy) {
                if (zx < 0 || zy < 0 || zx >= 65536 || zy >= 65536) continue;
                const uint32_t region = rd32(world + kRegions + 4 * uintptr_t((zx / 64) * 1024 + zy / 64));
                if (!region) continue;
                const uint32_t zone = rd32(uintptr_t(region) + kRegionZones + 4 * uintptr_t((zx % 64) * 64 + zy % 64));
                if (!zone) continue;
                const uint32_t first = rd32(uintptr_t(zone) + kZoneItems), last = rd32(uintptr_t(zone) + kZoneItems + 4);
                if (!first || last < first || (last - first) % kItemSize != 0 || (last - first) / kItemSize > 4096) continue;
                for (uintptr_t it = first; it < last; it += kItemSize) {
                    const uint8_t* b = reinterpret_cast<const uint8_t*>(it);
                    if (!dragon::egg::is_egg(b[0], b[1])) continue;
                    int64_t ip[3];
                    std::memcpy(ip, reinterpret_cast<const void*>(it + kItemPos), sizeof ip);
                    const double dx = double(ip[0] - pos[0]) / 65536.0, dy = double(ip[1] - pos[1]) / 65536.0, dz = double(ip[2] - pos[2]) / 65536.0;
                    const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (d > kGroundReach) continue;
                    ++n;
                    if (nearest < 0 || d < nearest) nearest = d;
                }
            }
        return n;
    }

    void ground_frame(double dt) {
        if (ground_want < 0) return;
        KyubuCreature p = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(p) != KY_OK || m.creature_get(p, info) != KY_OK) return;
        double nearest = -1.0;
        const int n = ground_eggs(info.pos, nearest);
        ground_wait_s += dt;
        if (n == ground_want) {
            m.info("draconix: ground %s: %d dragon egg(s) within %.0f blocks (nearest %.1f)", ground_label.c_str(), n, kGroundReach, nearest);
            ground_want = -1;
        } else if (ground_wait_s >= kGroundWaitS) {
            m.info("draconix: ground %s: still %d dragon egg(s), not %d, after %.0f s", ground_label.c_str(), n, ground_want, kGroundWaitS);
            ground_want = -1;
        }
    }

    void ground_command(const std::string& a, KyubuPrintFn print, void* ctx) {
        char label[32] = {};
        int want = 0;
        if (std::sscanf(a.c_str(), "ground %31s %d", label, &want) != 2 || want < 0) {
            print_to(print, ctx, "usage: ground <label> <count>");
            return;
        }
        ground_label = label;
        ground_want = want;
        ground_wait_s = 0.0;
        m.info("draconix: ground %s: waiting for %d dragon egg(s)", label, want);
        print_to(print, ctx, "waiting for " + std::to_string(want) + " dragon egg(s) on the ground");
    }

    // A creature of this side's World as a game pointer, 0 for none: only for the HUD head (set_pet_head).
    uintptr_t client_creature_ptr(int64_t id) const {
        if (!ctrl_addr) return 0;
        uint32_t ctrl = 0;
        std::memcpy(&ctrl, reinterpret_cast<void*>(ctrl_addr), sizeof ctrl);
        if (!ctrl) return 0;
        const uintptr_t node = find_node(uintptr_t(ctrl) + 0x2E4 + kWorldCreatures, id);
        return node ? rd32(node + kNodeValue) : 0;
    }

    void hatch_news(const dragon::egg::HatchMsg& msg) {
        ClientHatch h;
        h.msg = msg;
        client_hatches.push_back(h);
        if (hatch_clip_ms <= 0) hatch_clip_ms = dragon::egg::clip_duration_ms(files.text("data/hatch.anim.toml"));
        const int64_t me = local_player_id();
        m.info("draconix: egg %lld hatched for player %lld (this player %lld)", (long long)msg.egg, (long long)msg.breaker, (long long)me);
        if (msg.breaker != me || me == 0) return;
        KyubuCreature p = 0;
        if (m.creature_player(p) != KY_OK) return;
        const dragon::egg::Item it = dragon::egg::pet_item_of(msg.variant);
        KyubuItem item = {};
        item.size = sizeof item;
        item.type = it.type;
        item.sub_type = it.sub_type;
        item.rarity = it.rarity;
        item.material = it.material;
        item.modifier = it.modifier;
        item.level = it.level;
        const KyubuResult r = m.creature_pet_item_equip(p, item);
        m.info("draconix: %s dragon pet equipped (level 1) -> %d", msg.variant ? "black" : "red", int(r));
    }

    // Every frame: the companions of the hatches. The owner's pet_id names the companion; it is the Dragon one that is near the egg.
    void hatch_frame() {
        for (size_t i = 0; i < client_hatches.size();) {
            ClientHatch& h = client_hatches[i];
            if (++h.frames > 1800) {   // about 30 s
                m.warn("draconix: no dragon companion appeared for the hatch of egg %lld", (long long)h.msg.egg);
                client_hatches.erase(client_hatches.begin() + long(i));
                continue;
            }
            KyubuCreature c = 0;
            KyubuCreatureInfo info = {};
            if (!h.pet) {
                KyubuCreature owner = 0;
                KyubuCreatureInfo oi = {};
                const int64_t pid = creature_by_id(h.msg.breaker, owner, oi) ? oi.pet_id : 0;
                if (pid == 0 || !creature_by_id(pid, c, info)) {
                    ++i;
                    continue;
                }
                const double dx = double(info.pos[0] - h.msg.pos[0]) / 65536.0, dy = double(info.pos[1] - h.msg.pos[1]) / 65536.0;
                if (info.entity_type != dragon::kEntityTypeDragon || info.hostile_type != 5 || info.hp <= 0.0f || dx * dx + dy * dy > 64.0) {
                    ++i;
                    continue;
                }
                const uint8_t v = h.msg.variant ? 1 : 0;
                const int ready = body_state(pet_body(v));
                if (ready > 0) {   // its body is still being made
                    ++i;
                    continue;
                }
                if (ready < 0) {
                    m.warn("draconix: the dragon body cannot be made: the hatched pet has none");
                    client_hatches.erase(client_hatches.begin() + long(i));
                    continue;
                }
                // A hatched pet is level 1 (the item the hatch equips). The creature's own level can still be the old pet's or the owner's at this
                // moment, which would give the hatchling the old dragon's size for the wake-up: size it by the item's level.
                KyubuResult r = m.creature_body_attach(c, body[pet_body(v)], dragon::pet::scale_at(dragon::egg::pet_item_of(v).level, tuning.pet_scale));
                if (r == KY_OK) set_pet_head(pid, v);
                if (r == KY_OK) m.creature_body_fill(c, kBodyFill);
                if (r == KY_OK) r = m.creature_body_play(c, "hatch", 0, 0, 0);
                m.info("draconix: %s body on the hatched dragon pet %lld, hatch (%d ms) -> %d", v ? "black" : "red", (long long)pid, hatch_clip_ms, int(r));
                if (r != KY_OK) {
                    client_hatches.erase(client_hatches.begin() + long(i));
                    continue;
                }
                h.pet = pid;
                h.frames = 0;
                ++i;
                continue;
            }
            // the hatch clip holds its last frame (the idle's first); the idle takes over when it has run its length
            KyubuBodyState st = {};
            st.size = sizeof st;
            KyubuBodyMarker marks[1] = {};
            uint32_t nmarks = 0;
            if (m.creature_find(h.pet, c) == KY_OK && m.creature_get(c, info) == KY_OK && info.entity_type != dragon::kEntityTypeDragon) {   // swapped during the wake-up
                m.creature_body_attach(c, 0, 0.0f);
                client_hatches.erase(client_hatches.begin() + long(i));
                continue;
            }
            if (m.creature_find(h.pet, c) != KY_OK || m.creature_body_read(c, &st, marks, 1, &nmarks) != KY_OK) {
                client_hatches.erase(client_hatches.begin() + long(i));   // gone
                continue;
            }
            if (st.clip >= 0 && st.clip < kClipCount && std::strcmp(kClips[st.clip], "hatch") == 0 && st.time_ms >= float(hatch_clip_ms)) {
                const KyubuResult r = m.creature_body_play(c, "idle", 0, KY_BODY_LOOP, 0);
                m.info("draconix: hatched dragon pet %lld stands, idle -> %d", (long long)h.pet, int(r));
                client_hatches.erase(client_hatches.begin() + long(i));
                continue;
            }
            ++i;
        }
    }

    // ---- the pet's body and clips, client side. Every Dragon pet in this World (the creature a player's pet_id names, hostile
    // type 5, entity type 101) wears the dragon body at pet_scale, the colour of its owner's pet item (material 1: black). The loader drops a body
    // with its creature's death, so a pet with hp and no body gets it again (the 20 s return, a rebuild). The walk clips follow the pick the server
    // side tells on `draconix:pet`, as the boss's do (state.hpp); the hatch (hatch_frame) has its pet until it ends.
    struct ClientPet {
        int64_t id = 0, owner = 0;
        uint8_t variant = 0;
        int body_variant = -1;   // the colour of the body that is on, -1 for none
        int body_tier = -1;      // the size tier of that body (growth.hpp), -1 for none
        int body_index = -1;     // which of the Draconix bodies is on (the pet's half-detail one, or from level 80 the boss's), -1 for none
        float scale = 0.0f;      // the body's blocks a voxel at the pet's level now
        unsigned attached = 0;   // how many times the body has been put on (the return after a death puts it on again)
        bool need_body = false;  // it died: the body the loader burst is hidden for good, a new one goes on at the return
        uint32_t seen_seq = 0xFFFFFFFFu;
        bool seen = false;
        double px = 0, py = 0;
        float vx = 0, vy = 0;
        unsigned frames = 0;
        look::State look;            // the look at its target in a bite or fire, as the server side runs it
        look::Offsets offsets = {};
        double carry[dragon::fxmath::kMaxEmitters] = {};
        std::string snd_clip;        // the clip of last frame and its time then: the sounds between the two times are played
        float snd_ms = 0;
        uint32_t bites_heard = 0;
        bool bites_known = false;
    };
    std::vector<ClientPet> client_pets;
    std::vector<state::StateMsg> pet_states;       // the latest of each pet (frame thread)
    std::vector<state::StateMsg> pet_inbox;        // from the channel (under egg_mu)

    static void KYUBU_CALL on_pet_state(uint32_t, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        state::StateMsg msg = {};
        if (len < sizeof msg) return;
        std::memcpy(&msg, data, sizeof msg);
        if (!state::valid(msg)) return;
        std::lock_guard<std::mutex> lock(self->egg_mu);
        if (self->pet_inbox.size() < 256) self->pet_inbox.push_back(msg);
    }

    bool hatching_for(int64_t owner) const {
        for (const ClientHatch& h : client_hatches)
            if (h.msg.breaker == owner) return true;
        return false;
    }

    // Each frame, so a new or swapped-in pet has its body and HUD head before it is drawn: the Dragon pets of the players of this World, and the
    // colour of each owner's pet item.
    //
    // The owner is the pet's `parent_owner` (the replicated CreatureData field, KyubuCreatureInfo.owner_id): it is what a joined
    // client has. The companion id the game keeps on the owner (+0x11C8, KyubuCreatureInfo.pet_id) is written by the World that
    // builds the pet, so it is the better link where it exists (the local World), and it alone does not exist on a joined client.
    void pet_scan() {
        KyubuCreature me = 0;
        if (m.creature_player(me) != KY_OK) return;
        std::vector<KyubuCreatureInfo> companions;
        for (const KyubuCreature c : creatures(1u << 5)) {
            KyubuCreatureInfo info = {};
            if (m.creature_get(c, info) == KY_OK && info.entity_type == dragon::kEntityTypeDragon) companions.push_back(info);
        }
        if (companions.empty()) return;   // this runs each frame
        for (const KyubuCreature oc : creatures(1u << 0)) {
            KyubuCreatureInfo oi = {};
            if (m.creature_get(oc, oi) != KY_OK) continue;
            const int64_t oid = oi.id;
            int64_t pid = (oi.pet_id != 0 && oi.pet_id != oid) ? int64_t(oi.pet_id) : 0;
            bool by_owner = false;
            if (pid == 0 || std::none_of(companions.begin(), companions.end(), [pid](const KyubuCreatureInfo& c) { return c.id == pid; })) {
                // Its companion id is not set here (a joined client): the pet says who owns it.
                pid = 0;
                for (const KyubuCreatureInfo& c : companions)
                    if (c.owner_id == oid) {
                        pid = c.id;
                        by_owner = true;
                        break;
                    }
                if (pid == 0) continue;
            }
            ClientPet* p = nullptr;
            for (ClientPet& q : client_pets)
                if (q.id == pid) p = &q;
            const bool fresh = p == nullptr;
            if (!p) {
                if (client_pets.size() >= 32) continue;
                client_pets.emplace_back();
                p = &client_pets.back();
                p->id = pid;
                p->variant = 255;
            }
            if (fresh && by_owner)
                m.info("draconix: dragon pet %lld is player %lld's (by its owner; no companion id on this side)", (long long)pid, (long long)oid);
            p->owner = oid;
            KyubuItem item = {};
            item.size = sizeof item;
            if (m.creature_pet_item_get(oc, &item) == KY_OK && dragon::egg::is_dragon_pet_item(int(item.type), int(item.sub_type)))
                p->variant = dragon::pet::colour_of_material(int(item.material));
            else if (p->variant == 255)
                p->variant = 0;
        }
    }

    const state::StateMsg* pet_state_of(int64_t id) const {
        for (const state::StateMsg& s : pet_states)
            if (s.id == id) return &s;
        return nullptr;
    }

    // The effects of a pet's clip: the fire while the bite or flame clip switches it on, at the pet's scale (fx.hpp takes the body's scale
    // in its Place), and the clip's markers.
    void pet_effects(ClientPet& p, const KyubuCreatureInfo& info, const char* clip, float clip_ms, const KyubuBodyMarker* marks, uint32_t nmarks, float dt) {
        if (!fx || !poser.has_fx) return;
        const bool flame = std::strcmp(clip, "flame") == 0;
        if (!flame && nmarks == 0) return;
        dragon::fx::Place at;
        for (int i = 0; i < 3; ++i) at.pos[i] = info.pos[i];
        at.yaw = info.body_yaw;
        at.scale = p.scale;
        const kanimator::Solved s = poser.solve(clip, clip_ms, false, &p.offsets, p.look.weight, p.scale);
        fx->purple = p.variant == uint8_t(dragon::Variant::Black);
        if (flame) fx->continuous(s, at, p.carry, dt, attacks::flame_amount(clip_ms, brain_params.flame_on_ms, brain_params.flame_off_ms));
        for (uint32_t k = 0; k < nmarks; ++k) {
            if (marks[k].clip < 0 || marks[k].clip >= kClipCount) continue;
            m.info("draconix: dragon pet %lld marker %s of %s", (long long)p.id, marks[k].name, kClips[marks[k].clip]);
            fx->marker(marks[k].name, s, at);
        }
    }

    // The sounds of a pet's clips: the boss's cues as the clip's time passes them, and the chomp on each bite the server side counts as landed.
    void pet_sounds(ClientPet& p, const KyubuCreatureInfo& info, const state::StateMsg* ms, const char* clip, float clip_ms, float dt) {
        (void)dt;
        const bool same = p.snd_clip == clip && clip_ms >= p.snd_ms;
        const float prev = same ? p.snd_ms : (clip_ms < 250.0f ? -1.0f : clip_ms);
        dragon::sound::passed(clip, prev, clip_ms, [&](const dragon::sound::Cue& c) {
            play_sound(p.id, info, c.file, c.volume * dragon::pet::kSoundVolume * dragon::pet::cue_share(c.file), c.pitch * dragon::pet::kSoundPitch, clip);
        });
        if (ms) {
            if (!p.bites_known) {
                p.bites_heard = ms->bites;
                p.bites_known = true;
            } else if (ms->bites != p.bites_heard) {
                p.bites_heard = ms->bites;
                play_sound(p.id, info, dragon::sound::kBiteLanded, dragon::pet::kSoundVolume, dragon::pet::kSoundPitch, "bite landed");
            }
        }
        p.snd_clip = clip;
        p.snd_ms = clip_ms;
    }

    // The companion's HUD frame draws the creature's own head model (Creature+0x8C, cube::AppearanceData.head_model, a model slot;
    // which the body's hide mask does not reach, so it would show the game's Dragon head. The pet's head slot is set to the mod's
    // head-and-jaw model (the body hides the game's parts in the world, so nothing is drawn twice). Written every frame: the game rebuilds a pet's
    // appearance when it rebuilds the companion.
    void set_pet_head(int64_t id, uint8_t variant) {
        constexpr uint32_t kCreatureHeadModel = 0x8C;
        const uint32_t slot = m.model_slot(id_of(piece_file(kPortraitHeadFile, variant)).c_str());
        if (slot == 0xFFFFFFFFu || slot > 0x7FFF) return;
        const uintptr_t cp = client_creature_ptr(id);
        if (!cp) return;
        const int16_t want = int16_t(slot);
        int16_t now = 0;
        std::memcpy(&now, reinterpret_cast<void*>(uintptr_t(cp) + kCreatureHeadModel), 2);
        if (now == want) return;
        std::memcpy(reinterpret_cast<void*>(uintptr_t(cp) + kCreatureHeadModel), &want, 2);
        m.info("draconix: dragon pet %lld head model %d -> %d (the HUD frame)", (long long)id, int(now), int(want));
    }

    // ---- the rider's side (the client): the rule, the mount, getting off. The pet's side is pet_ridden.
    int64_t ride_pet_id = 0;           // the pet the game last asked the rule about (the local player's companion)
    dragon::pet::RideWatch ride_watch;
    float ride_off_wait = 0.0f;        // R was let go while riding: the rider gets off when this runs out (kRideOffDelayS)

    // ---- the flight, on the rider's client. The step runs at gravityStartSite: the game has applied its speed cap, so a velocity written here is the one
    // flown, and the `flying` flag keeps the height through the gravity that follows. Forward and side come from the push the game makes of its movement keys, which leaves out a chat box; Space and Shift from input.key.
    // Read from the game controller: the local player's pointer (the flight and water hooks are given a creature pointer) and whether a
    // chat box has the keys. No call gives either.
    static constexpr uintptr_t kCtrlPlayer = 0x8006D0, kCtrlEngine = 0x800710, kEngineFocus = 0xCC;   // Engine::getFocusWidget
    bool space_held = false, shift_held = false;   // from input.key
    dragon::pet::RideFlight ride_flight;
    dragon::pet::RideFlyTuning fly_tuning;
    float cam_fx = 0.0f, cam_fy = 1.0f;
    bool cam_ok = false;
    bool ride_leave = false;           // R in the air: it goes down, and the rider gets off on landing
    bool ride_landed_off = false;      // ... it has landed
    uint8_t told_clip = uint8_t(brain::Clip::Move);
    float told_clip_s = 0.0f;
    int64_t fly_log_pos[3] = {0, 0, 0};
    bool fly_log_have = false;

    static void KYUBU_CALL ride_fly_site(KyubuCpuContext* ctx, void* user) {
        uint32_t creature = 0;
        int32_t ms = 0;
        std::memcpy(&creature, reinterpret_cast<void*>(uintptr_t(ctx->ebp) - kLandCreatureAt), 4);
        std::memcpy(&ms, reinterpret_cast<void*>(uintptr_t(ctx->ebp) + 8), 4);
        static_cast<Draconix*>(user)->ride_fly_step(creature, ms);
    }

    bool water_level_logged = false;

    // In water the game blends a creature's pitch toward -60 degrees. The draw turns a rider about the mount's centre, so that tilt throws a rider seated on the dragon far
    // forward. For the local rider of a Dragon the blend is handed a level target instead. At this site EDI is the creature and [ESP+4] the blend's pointer to its target.
    static void KYUBU_CALL ride_water_tilt_site(KyubuCpuContext* ctx, void* user) {
        static const float level = 0.0f;
        Draconix* self = static_cast<Draconix*>(user);
        int64_t id = 0;
        std::memcpy(&id, reinterpret_cast<void*>(uintptr_t(ctx->edi) + 0x08), sizeof id);
        for (const ClientPet& p : self->client_pets)
            if (p.id == id) {
                const float* target = &level;
                std::memcpy(reinterpret_cast<void*>(uintptr_t(ctx->esp) + 4), &target, sizeof target);
                return;
            }
        if (!g_ridden_pet || !self->ctrl_addr) return;
        const uint32_t gc = rd32(self->ctrl_addr);
        if (!gc || rd32(gc + kCtrlPlayer) != ctx->edi) return;
        KyubuCreature me = 0;
        KyubuCreatureState st = {};
        if (self->m.creature_player(me) != KY_OK || !self->state_of(me, st) || st.mode != dragon::pet::kModeRide) return;
        const float* target = &level;
        std::memcpy(reinterpret_cast<void*>(uintptr_t(ctx->esp) + 4), &target, sizeof target);
        if (!self->water_level_logged && (st.contact & KY_CONTACT_WATER)) {   // once, so a play log shows the hold ran
            self->water_level_logged = true;
            self->m.info("draconix: the rider is held level in water");
        }
    }

    // The `flying` flag saves the vertical velocity at gravityStartSite and puts it back after the gravity, so a value written at that site can be lost (the two hooks share
    // it). The World step comes before the creatures: the height's speed is written here.
    void ride_fly_world_step() {
        if (!dragon::pet::ride_in_air(ride_flight)) return;
        KyubuCreature me = 0;
        if (m.creature_player(me) != KY_OK || !me) return;
        KyubuCreatureState set = {};
        set.size = sizeof set;
        set.fields = KY_STATE_VELOCITY;
        for (int i = 0; i < 3; ++i) set.velocity[i] = ride_flight.v[i];
        m.creature_state_set(me, &set);
    }

    // The flight camera. The flight clips raise the rider well above the point the game's camera follows, so the focus rises with the seat and the camera
    // backs off. EAX holds the address of the blend's target at both sites; it is pointed at a copy, so the game's own height and wheel distance are never written.
    dragon::pet::RideCamera ride_camera;
    int64_t ride_camera_height = 0;
    float ride_camera_wheel = 0.0f;

    void ride_camera_frame(double dt) {
        KyubuCreature me = 0;
        if (m.creature_player(me) != KY_OK || !me) {
            ride_camera = dragon::pet::RideCamera{};
            return;
        }
        const bool flight = g_ridden_pet != 0 && (dragon::pet::ride_in_air(ride_flight) || ride_flight.land_s > 0.0f);
        dragon::pet::ride_camera_step(ride_camera, flight, g_ride_seat[2], float(dt));
    }

    static void KYUBU_CALL ride_camera_focus_site(KyubuCpuContext* ctx, void* user) {
        auto* self = static_cast<Draconix*>(user);
        if (!(self->ride_camera.lift > 0.0f)) return;
        std::memcpy(&self->ride_camera_height, reinterpret_cast<void*>(uintptr_t(ctx->eax)), sizeof self->ride_camera_height);
        self->ride_camera_height += int64_t(self->ride_camera.lift * 65536.0f);
        ctx->eax = uint32_t(reinterpret_cast<uintptr_t>(&self->ride_camera_height));
    }

    static void KYUBU_CALL ride_camera_zoom_site(KyubuCpuContext* ctx, void* user) {
        auto* self = static_cast<Draconix*>(user);
        if (!(self->ride_camera.zoom > 0.0f)) return;
        float wheel = 0.0f;
        std::memcpy(&wheel, reinterpret_cast<void*>(uintptr_t(ctx->eax)), sizeof wheel);
        self->ride_camera_wheel = dragon::pet::ride_camera_distance(wheel, self->ride_camera);
        ctx->eax = uint32_t(reinterpret_cast<uintptr_t>(&self->ride_camera_wheel));
    }

    void ride_flag(KyubuCreature me, bool on) {
        KyubuCreatureInfo info = {};
        if (m.creature_get(me, info) != KY_OK) return;
        const uint32_t want = on ? info.flags | KY_CREATURE_FLYING : info.flags & ~uint32_t(KY_CREATURE_FLYING);
        if (want != info.flags) m.creature_set_flags(me, want);
    }

    void ride_clip_tell(int64_t rider, float dt) {
        const uint8_t clip = uint8_t(ride_flight.clip);
        told_clip_s += dt;
        if (clip == told_clip && (clip == uint8_t(brain::Clip::Move) || told_clip_s < 1.0f)) return;
        dragon::pet::RideClipMsg msg = {};
        msg.pet = ride_pet_id;
        msg.rider = rider;
        msg.clip = clip;
        m.send(dragon::pet::kRideChannel, KY_CONN_SERVER, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&msg), sizeof msg));
        told_clip = clip;
        told_clip_s = 0.0f;
    }

    // The ride has ended with the dragon in the air (the pet died, eating, the glider): the rider falls as anyone does.
    void ride_fly_abort(KyubuCreature me, int64_t rider) {
        ride_flight = dragon::pet::RideFlight{};
        ride_leave = false;
        ride_landed_off = false;
        fall_logged = false;
        ride_flag(me, false);
        ride_clip_tell(rider, 0.0f);
        m.info("draconix: the flight ended in the air");
    }

    void ride_fly_step(uintptr_t c, int32_t ms) {
        namespace pt = dragon::pet;
        if (!c || ms <= 0 || !ctrl_addr) return;
        const uint32_t gc = rd32(ctrl_addr);
        if (!gc || rd32(gc + kCtrlPlayer) != c) return;
        KyubuCreature me = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(me) != KY_OK || !me || m.creature_get(me, info) != KY_OK) return;
        KyubuCreatureState st = {};
        if (!state_of(me, st)) return;
        const uint32_t mode = st.mode;
        const int32_t stun = st.stun_ms;
        const bool up = pt::ride_in_air(ride_flight);
        if (up && (!(info.hp > 0.0f) || !g_ridden_pet)) {   // the rider died, or the pet is gone: nothing may leave them hanging under the flag
            ride_fly_abort(me, info.id);
            return;
        }
        if (mode != pt::kModeRide) {
            if (!up) {
                ride_leave = false;
                ride_landed_off = false;
                if (ride_flight.clip != brain::Clip::Move || ride_flight.land_s > 0.0f) {   // got off during the `land` clip: the next ride starts clean
                    ride_flight = pt::RideFlight{};
                    told_clip = uint8_t(brain::Clip::Move);
                }
                return;
            }
            if (stun <= 0) {
                ride_fly_abort(me, info.id);
                return;
            }
            KyubuCreatureState keep = {};   // a stun does not throw a flying rider off; the game clears the mode on every stunned step (0x6184E4)
            keep.size = sizeof keep;
            keep.fields = KY_STATE_MODE;
            keep.mode = pt::kModeRide;
            m.creature_state_set(me, &keep);
        }
        if (!g_ridden_pet) return;

        // The game leans a creature into a turn by up to 45 degrees (0x6191C0, just before this site), from the angle between its velocity and its push. The draw
        // turns a rider about the mount's centre, so with the seat high on the dragon a lean throws the rider off its back. The dragon does not lean: nor does the rider.
        // The game's riding stamina stays full, so it never ends the ride; the flight spends the player's bar.
        {
            KyubuCreatureState upright = {};
            upright.size = sizeof upright;
            upright.fields = KY_STATE_BODY_ROLL | KY_STATE_RIDING_STAMINA;
            upright.body_roll = 0.0f;
            upright.riding_stamina = 1.0f;
            m.creature_state_set(me, &upright);
        }

        pt::RideFlyInput in;
        in.dt = float(ms) / 1000.0f;
        if (cam_ok) {
            in.fx = cam_fx;
            in.fy = cam_fy;
        } else {
            const float yaw = info.body_yaw * 3.14159265f / 180.0f;
            in.fx = -std::sin(yaw);
            in.fy = std::cos(yaw);
        }
        const float* accel = st.accel;
        in.forward = (accel[0] * in.fx + accel[1] * in.fy) / pt::kFlyWalkForce;
        in.side = (-accel[0] * in.fy + accel[1] * in.fx) / pt::kFlyWalkForce;
        std::memcpy(in.v, st.velocity, sizeof in.v);
        in.on_ground = (st.contact & KY_CONTACT_GROUND) != 0;
        in.in_water = (st.contact & KY_CONTACT_WATER) != 0;
        in.stunned = stun > 0;
        in.leave = ride_leave;
        in.moving = accel[0] * accel[0] + accel[1] * accel[1] > 0.0f;   // a movement key: the speed left over from the flight must not cut the `land` clip
        const uint32_t engine = rd32(gc + kCtrlEngine);
        const bool typing = engine && rd32(engine + kEngineFocus) != 0;   // a chat box has the keys: Space is a letter there
        in.climb = !typing && space_held;
        in.dive = !typing && shift_held;
        if (in.climb && !up) m.creature_stamina_get(me, &in.stamina);
        if (up) {
            KyubuCreatureStats stats = {};
            stats.size = sizeof stats;
            if (m.creature_stats_get(me, &stats) == KY_OK && stats.riding_speed > 0.0f) in.boost = stats.riding_speed;
        }

        const pt::RideFlyOut out = pt::ride_fly_rule(ride_flight, in, fly_tuning);
        if (out.took_off) {
            ride_flag(me, true);
            ++fly_count;
            m.info("draconix: the dragon takes off: flight %d (stamina %.2f)", fly_count, double(ride_flight.stamina));
        }
        if (out.write_v) {
            KyubuCreatureState set = {};
            set.size = sizeof set;
            set.fields = KY_STATE_VELOCITY;
            for (int i = 0; i < 3; ++i) set.velocity[i] = out.v[i];
            m.creature_state_set(me, &set);
        }
        if (out.flying) m.creature_stamina_set(me, out.stamina);
        if (up && ride_flight.phase == pt::RideFlyPhase::Air && ride_flight.stamina <= 0.0f && !fall_logged) {
            fall_logged = true;
            m.info("draconix: out of stamina: the dragon falls");
        }
        if (out.landed) {
            ride_flag(me, false);
            fall_logged = false;
            m.info("draconix: the dragon lands: flight %d%s", fly_count, in.in_water ? " in water" : "");
        }
        if (ride_leave && !pt::ride_in_air(ride_flight) && !(ride_flight.land_s > 0.0f)) {   // R in the air: the rider gets off when the `land` clip is over
            ride_leave = false;
            ride_landed_off = true;
        }
        ride_clip_tell(info.id, in.dt);
    }
    bool fall_logged = false;
    int fly_count = 0;                 // the take-offs so far, so each flight has its own log lines

    // `dragon fly log <label>` and `dragon fly stamina <0 to 1>`, for testing: logs the flight, and sets the bar to run it down.
    void fly_command(const std::string& a, KyubuPrintFn print, void* ctx) {
        namespace pt = dragon::pet;
        KyubuCreature me = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(me) != KY_OK || m.creature_get(me, info) != KY_OK) {
            print_to(print, ctx, "no player");
            return;
        }
        double value = 0.0;
        char label[32] = {};
        if (std::sscanf(a.c_str(), "fly stamina %lf", &value) == 1) {
            if (pt::ride_in_air(ride_flight)) ride_flight.stamina = float(value);
            const KyubuResult r = m.creature_stamina_set(me, float(value));
            m.info("draconix: fly stamina set to %.3f -> %d", value, int(r));
            print_to(print, ctx, "stamina set");
            return;
        }
        if (std::sscanf(a.c_str(), "fly log %31s", label) == 1) {
            const double dx = fly_log_have ? double(info.pos[0] - fly_log_pos[0]) / 65536.0 : 0.0;
            const double dy = fly_log_have ? double(info.pos[1] - fly_log_pos[1]) / 65536.0 : 0.0;
            const double dz = fly_log_have ? double(info.pos[2] - fly_log_pos[2]) / 65536.0 : 0.0;
            for (int i = 0; i < 3; ++i) fly_log_pos[i] = info.pos[i];
            fly_log_have = true;
            static const char* const phases[3] = {"ground", "air", "fall"};
            float bar = 0.0f;
            m.creature_stamina_get(me, &bar);
            m.info("draconix: fly log %s: phase %s clip %s bar %.3f along %+.2f side %+.2f up %+.2f", label, phases[int(ride_flight.phase) & 3],
                   brain::clip_name(ride_flight.clip), double(bar), dx * cam_fx + dy * cam_fy, -dx * cam_fy + dy * cam_fx, dz);
            print_to(print, ctx, "logged");
            return;
        }
        print_to(print, ctx, "usage: dragon fly log <label> | fly stamina <0 to 1>");
    }

    // The game's question at the "[R] Ride" prompt and in each riding step: the pet's level decides. Game thread.
    static int32_t KYUBU_CALL on_ride_rule(const KyubuRideQuery* q, void* user) {
        Draconix* self = static_cast<Draconix*>(user);
        if (!q || q->size < sizeof(KyubuRideQuery)) return 0;
        KyubuCreature c = q->pet;
        if (!c && q->pet_id != 0) self->m.creature_find(q->pet_id, c);
        if (!c) return 0;
        KyubuCreatureInfo i = {};
        if (self->m.creature_get(c, i) != KY_OK || i.entity_type != dragon::kEntityTypeDragon) return 0;
        if (q->pet_id != 0) self->ride_pet_id = q->pet_id;
        else self->ride_pet_id = i.id;
        return dragon::pet::may_ride(i.level, self->tuning.ride_level) ? 1 : 0;
    }

    void ride_key(KyubuEvent& e) {
        if (!e.data || e.data_size < sizeof(KyubuKeyData)) return;
        const auto* k = static_cast<const KyubuKeyData*>(e.data);
        if (k->vk == VK_SPACE) space_held = k->down != 0;
        if (k->vk == VK_SHIFT || k->vk == VK_LSHIFT) shift_held = k->down != 0;
        if (dragon::pet::dismount_key(ride_watch, k->vk, k->down != 0, k->repeat != 0)) ride_off_wait = dragon::pet::kRideOffDelayS;
    }

    // Each frame: is the player riding; R, or the death of the pet, gets them off. The game's own way off is kept: an attack ends the ride, as
    // on any mount, so a rider may fight and finds themselves on their feet.
    // The rider stays on the dragon's back through every clip: the seat's place in the pose being drawn, against its place in `idle`, where the seat height
    // (ride_drop) is right. The flight clips lift the chest about 40 voxels above that. No body yet: the game's seat.
    void ride_seat_follow(KyubuCreature pet, int level, float rider_yaw) {
        const dragon::pet::SeatPiece& piece = pet_rig_text.empty() || dragon::pet::detailed(level) ? dragon::pet::kSeatFullBody : dragon::pet::kSeatHalfBody;
        float seat[3], now[3], rest[3], shift[3] = {0.0f, 0.0f, 0.0f};
        dragon::pet::seat_on_piece(piece, seat);
        if (m.creature_body_point(pet, "chest_m", seat, nullptr, 0.0f, now) == KY_OK && m.creature_body_point(pet, "chest_m", seat, "idle", 0.0f, rest) == KY_OK)
            dragon::pet::seat_shift(now, rest, rider_yaw, shift);
        ride_seat_set(shift[0], shift[1], shift[2]);
    }

    void ride_frame(double dt) {
        KyubuCreature me = 0;
        if (m.creature_player(me) != KY_OK || !me) {
            ride_watch = dragon::pet::RideWatch{};
            ride_flight = dragon::pet::RideFlight{};
            ride_leave = false;
            ride_landed_off = false;
            told_clip = uint8_t(brain::Clip::Move);
            g_ridden_pet = 0;
            g_dragon_rider = 0;
            ride_seat_set(0.0f, 0.0f, 0.0f);
            return;
        }
        KyubuCreatureState st = {};
        st.size = sizeof st;
        const bool state_ok = m.creature_state_get(me, &st) == KY_OK;
        bool riding = state_ok && st.mode == dragon::pet::kModeRide;
        if (state_ok && !riding && dragon::pet::ride_in_air(ride_flight) && st.stun_ms > 0) {   // a stun does not throw a flying rider off
            KyubuCreatureState keep = {};
            keep.size = sizeof keep;
            keep.fields = KY_STATE_MODE;
            keep.mode = dragon::pet::kModeRide;
            riding = m.creature_state_set(me, &keep) == KY_OK;
        }
        if (!riding) {
            g_ridden_pet = 0;
            g_dragon_rider = 0;
            ride_seat_set(0.0f, 0.0f, 0.0f);
        }
        const bool was = ride_watch.riding;
        dragon::pet::ride_watch_step(ride_watch, riding, float(dt));
        KyubuCreatureInfo info = {};
        if (m.creature_get(me, info) != KY_OK) return;
        // The mount is the player's companion, which the game names in its info.
        KyubuCreature pet = 0;
        KyubuCreatureInfo pi = {};
        const bool have_pet = info.pet_id != 0 && info.pet_id != info.id && m.creature_find(info.pet_id, pet) == KY_OK &&
                              m.creature_get(pet, pi) == KY_OK;
        const bool on_dragon = riding && have_pet && pi.entity_type == uint32_t(dragon::kEntityTypeDragon);
        if (riding != was) {
            if (!riding) m.info("draconix: the player got off the pet");
            else if (on_dragon) m.info("draconix: the player rides the Dragon pet");
            else m.info("draconix: the player rides the game's pet");
        }
        if (!riding) {
            ride_off_wait = 0.0f;
            return;
        }
        bool off = false;
        if (ride_off_wait > 0.0f && (ride_off_wait -= float(dt)) <= 0.0f) off = true;
        if (off && dragon::pet::ride_in_air(ride_flight)) {   // R in the air: the dragon lands first
            off = false;
            if (!ride_leave) m.info("draconix: R in the air: the dragon goes down to land");
            ride_leave = true;
        }
        if (ride_landed_off) {
            ride_landed_off = false;
            off = true;
        }
        ride_pet_id = on_dragon ? info.pet_id : 0;
        if (on_dragon) {
            g_ride_drop = dragon::pet::ride_seat_drop(dragon::pet::scale_at(pi.level, tuning.pet_scale), tuning.ride_drop);
            g_ridden_pet = uint32_t(uint64_t(info.pet_id));
            g_dragon_rider = uint32_t(uint64_t(info.id));
            ride_seat_follow(pet, pi.level, info.body_yaw);
        } else {
            g_ridden_pet = 0;
            g_dragon_rider = 0;
            ride_seat_set(0.0f, 0.0f, 0.0f);
        }
        if (on_dragon && dragon::pet::ride_ends(pi.hp)) {
            m.info("draconix: the ridden pet died: the rider gets off");
            off = true;
        }
        if (off) {
            ride_off_wait = 0.0f;
            KyubuCreatureState set = {};
            set.size = sizeof set;
            set.fields = KY_STATE_MODE;
            set.mode = 0;
            const KyubuResult r = m.creature_state_set(me, &set);
            m.info("draconix: the rider gets off -> %d", int(r));
        }
    }

    // `dragon pets <label>`, for testing: logs each Dragon pet this client draws, with its height and its owner's (it shows another
    // player's pet: in the air, and back on the ground after its rider got off in the air).
    void pets_command(const std::string& a, KyubuPrintFn print, void* ctx) {
        char label[32] = "pets";
        std::sscanf(a.c_str(), "pets %31s", label);
        int n = 0;
        for (const ClientPet& p : client_pets) {
            KyubuCreature c = 0, oc = 0;
            KyubuCreatureInfo info = {}, oi = {};
            if (m.creature_find(p.id, c) != KY_OK || m.creature_get(c, info) != KY_OK) continue;
            const bool owner = m.creature_find(p.owner, oc) == KY_OK && m.creature_get(oc, oi) == KY_OK;
            KyubuBodyState st = {};
            st.size = sizeof st;
            KyubuBodyMarker marks[1] = {};
            uint32_t nmarks = 0;
            const bool body = m.creature_body_read(c, &st, marks, 1, &nmarks) == KY_OK && st.clip >= 0 && st.clip < kClipCount;
            m.info("draconix: pets %s: dragon pet %lld of %lld, z %.1f, its owner's z %.1f, clip %s", label, (long long)p.id, (long long)p.owner,
                   double(info.pos[2]) / 65536.0, owner ? double(oi.pos[2]) / 65536.0 : -1.0, body ? kClips[st.clip] : "(no body)");
            ++n;
        }
        m.info("draconix: pets %s: %d dragon pet(s)", label, n);
        print_to(print, ctx, std::to_string(n) + " dragon pet(s) logged");
    }

    // The pet clips a client logs as it plays them: the attacks and the flight's (another player's pet is seen through them).
    static bool logged_pet_clip(const char* clip) {
        for (const char* c : {"bite", "flame", "fly", "hover", "climb", "glide", "land"})
            if (std::strcmp(clip, c) == 0) return true;
        return false;
    }

    void pet_frame(double dt) {
        if (!(dt > 0.0)) return;
        {
            std::lock_guard<std::mutex> lock(egg_mu);
            for (const state::StateMsg& msg : pet_inbox) {
                bool found = false;
                for (state::StateMsg& s : pet_states)
                    if (s.id == msg.id) {
                        s = msg;
                        found = true;
                    }
                if (!found && pet_states.size() < 64) pet_states.push_back(msg);
            }
            pet_inbox.clear();
        }
        pet_scan();
        for (size_t i = 0; i < client_pets.size();) {
            ClientPet& p = client_pets[i];
            KyubuCreature c = 0;
            KyubuCreatureInfo info = {};
            const bool exists = m.creature_find(p.id, c) == KY_OK && m.creature_get(c, info) == KY_OK;
            if (!exists || info.entity_type != dragon::kEntityTypeDragon) {   // unequipped, the World left, or swapped to another pet under the same id
                if (exists) {
                    const KyubuResult r = m.creature_body_attach(c, 0, 0.0f);
                    m.info("draconix: pet %lld is no longer a dragon: body removed -> %d", (long long)p.id, int(r));
                } else {
                    m.info("draconix: dragon pet %lld left this World (its owner left, or it went out of reach)", (long long)p.id);
                }
                for (size_t k = 0; k < pet_states.size(); ++k)
                    if (pet_states[k].id == p.id) {
                        pet_states.erase(pet_states.begin() + long(k));
                        break;
                    }
                client_pets.erase(client_pets.begin() + long(i));
                continue;
            }
            ++i;
            if (hatching_for(p.owner)) continue;   // hatch_frame has this one
            KyubuBodyState st = {};
            st.size = sizeof st;
            KyubuBodyMarker marks[8] = {};
            uint32_t nmarks = 0;
            const bool has_body = m.creature_body_read(c, &st, marks, 8, &nmarks) == KY_OK && st.clip >= 0 && st.clip < kClipCount;
            if (p.variant > 1) continue;   // the owner's item is not known yet
            set_pet_head(p.id, p.variant);
            if (!(info.hp > 0.0f)) {   // dead: the loader bursts the body and keeps it hidden; the 20 s return needs a new one
                p.need_body = true;
                continue;
            }
            const int tier = dragon::pet::tier_of(info.level);
            p.scale = dragon::pet::scale_at(info.level, tuning.pet_scale);
            const uint8_t want_body = pet_body_at(p.variant, info.level);   // from level 80 the boss's full-detail body
            if (has_body && p.body_variant < 0 && !p.need_body) {   // the hatch put this body on
                p.body_variant = int(p.variant);
                p.body_tier = tier;
                p.body_index = int(pet_body(p.variant));
            }
            if (p.need_body || !has_body || p.body_variant != int(p.variant) || p.body_tier != tier || p.body_index != int(want_body)) {
                const int ready = body_state(want_body);
                if (ready > 0) continue;   // its body is still being made
                if (ready < 0) {
                    if (p.frames++ % 600 == 0) m.warn("draconix: the dragon body cannot be made: a dragon pet stays without one");
                    continue;
                }
                KyubuResult r = m.creature_body_attach(c, body[want_body], p.scale);
                if (r == KY_OK) m.creature_body_fill(c, kBodyFill);
                if (r == KY_OK) r = m.creature_body_play(c, "idle", 0, KY_BODY_LOOP, 0);
                m.info("draconix: %s %s body on dragon pet %lld (#%u, hp %.1f, level %d, tier %d, scale %.4f) -> %d", p.variant ? "black" : "red",
                       dragon::pet::detailed(info.level) ? "detailed" : "pet", (long long)p.id, p.attached + 1, double(info.hp), info.level, tier, double(p.scale), int(r));
                if (r == KY_OK) {
                    ++p.attached;
                    p.need_body = false;
                    p.body_variant = int(p.variant);
                    p.body_tier = tier;
                    p.body_index = int(want_body);
                    p.seen_seq = 0xFFFFFFFFu;
                    p.seen = false;
                }
                continue;
            }
            // the speed the game shows, smoothed over about 0.1 s
            const double cpx = double(info.pos[0]) / 65536.0, cpy = double(info.pos[1]) / 65536.0;
            if (!p.seen) {
                p.seen = true;
                p.px = cpx;
                p.py = cpy;
            }
            const float a = float(1.0 - std::exp(-dt / 0.1));
            p.vx += (float((cpx - p.px) / dt) - p.vx) * a;
            p.vy += (float((cpy - p.py) / dt) - p.vy) * a;
            p.px = cpx;
            p.py = cpy;
            const float speed = std::sqrt(p.vx * p.vx + p.vy * p.vy);
            const char* clip = kClips[st.clip];
            float clip_ms = st.time_ms;
            const state::StateMsg* ms = pet_state_of(p.id);
            if (ms) {
                const uint32_t before = p.seen_seq;
                const state::Start pl = state::playback(*ms, p.seen_seq, clip, st.time_ms, true);
                if (pl.play) {
                    const KyubuResult r = m.creature_body_play(c, pl.clip, pl.start_ms, pl.loop ? KY_BODY_LOOP : 0, pl.fade_ms);
                    if (r == KY_OK) {
                        clip = pl.clip;
                        clip_ms = pl.start_ms;
                        if (logged_pet_clip(pl.clip)) {   // an attack or a flight clip, on every client that sees the pet
                            KyubuCreature oc = 0;
                            KyubuCreatureInfo oi = {};
                            const bool owner = m.creature_find(p.owner, oc) == KY_OK && m.creature_get(oc, oi) == KY_OK;
                            m.info("draconix: dragon pet %lld plays %s seq %u target %lld, z %.1f, its owner's z %.1f", (long long)p.id, pl.clip, p.seen_seq,
                                   (long long)ms->target, double(info.pos[2]) / 65536.0, owner ? double(oi.pos[2]) / 65536.0 : -1.0);
                        }
                    } else {
                        p.seen_seq = before;
                    }
                }
            }
            const move::Gait playing = move::gait_of_clip(clip);
            const bool attack_clip = ms && (brain::Clip(ms->clip) == brain::Clip::Bite || brain::Clip(ms->clip) == brain::Clip::Flame);
            m.creature_body_rate(c, playing != move::Gait::Stand ? dragon::pet::foot_rate(playing, speed, p.scale, tuning.pet_scale)
                                                                  : attack_clip && ms->rate > 0.0f ? ms->rate : 1.0f);
            // the look at what the server side names (its enemy, or its owner when close), the fire's and the bite's volumes' effects, and the sounds
            KyubuCreature tc = 0;
            KyubuCreatureInfo tinfo = {};
            const bool has_target = ms && ms->target != 0 && m.creature_find(ms->target, tc) == KY_OK && m.creature_get(tc, tinfo) == KY_OK;
            p.offsets = look_step(p.look, info.pos, info.body_yaw, clip, clip_ms, has_target ? tinfo.pos : nullptr, float(dt), p.scale);
            m.creature_body_offset(c, 0, 0, p.offsets.root_pos, kLookGroup);
            m.creature_body_offset(c, 2, 0, p.offsets.head_pos, kLookGroup);
            m.creature_body_offset(c, 1, 1, p.offsets.body_rot, kLookGroup);
            m.creature_body_weight(c, kLookGroup, p.look.weight);
            pet_effects(p, info, clip, clip_ms, marks, nmarks, float(dt));
            pet_sounds(p, info, ms, clip, clip_ms, float(dt));
            if (++p.frames % 120 == 1 && playing != move::Gait::Stand)
                m.info("draconix: dragon pet %lld clip %s at %.0f ms speed %.2f", (long long)p.id, clip, double(st.time_ms), double(speed));
        }
    }

    std::string read_player_name() const {
        KyubuCreature p = 0;
        if (m.creature_player(p) != KY_OK) return "";
        return name_of(p);
    }

    std::string egg_book_path() const {
        char dir[512] = {};
        if (m.api()->mod_data_dir(m.handle(), dir, sizeof dir) != KY_OK) return "";
        return std::string(dir) + "/egg_returns.txt";
    }
    void egg_book_load() {
        if (egg_book_loaded) return;
        egg_book_loaded = true;
        const std::string path = egg_book_path();
        if (!path.empty()) egg_book = dragon::egg::Book::parse(slurp(path));
    }
    void egg_book_save() const {
        const std::string path = egg_book_path();
        if (path.empty()) return;
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        const std::string text = egg_book.text();
        f.write(text.data(), std::streamsize(text.size()));
    }

    KyubuItem egg_item(uint8_t variant) const {
        const dragon::egg::Item it = dragon::egg::item_of(variant);
        KyubuItem item = {};
        item.size = sizeof item;
        item.type = it.type;
        item.sub_type = it.sub_type;
        item.rarity = it.rarity;
        item.material = it.material;
        item.modifier = it.modifier;
        item.level = it.level;
        return item;
    }

    // An egg goes back into the placer's bags: at once when the character is in the World, else it is written to the book.
    void egg_give_back(uint8_t variant, const std::string& owner, const char* why) {
        KyubuCreature p = 0;
        if (m.creature_player(p) == KY_OK && (owner.empty() || owner == read_player_name())) {
            const KyubuResult r = m.creature_give_item(p, egg_item(variant));
            m.info("draconix: %s egg back in the bags (%s) -> %d", variant ? "black" : "red", why, int(r));
            if (r == KY_OK) return;
        }
        egg_book_load();
        egg_book.add(owner, variant);
        egg_book_save();
        m.info("draconix: %s egg owed to %s (%s)", variant ? "black" : "red", owner.c_str(), why);
    }

    static constexpr float kEggAhead = 1.5f;   // blocks in front of the player that a used egg is set down
    // The item-use callback of both eggs: nonzero takes one egg from the stack.
    static int32_t KYUBU_CALL on_egg_use(const KyubuItemUse* use, void* user) { return static_cast<Draconix*>(user)->use_egg(*use); }
    int32_t use_egg(const KyubuItemUse& use) {
        const uint8_t variant = uint8_t(dragon::egg::variant_of(use.sub_type));
        if (!eggs_out.may_place(tuning.eggs_out_max) || egg_placing > 0) {
            // no chat call exists in the loader: the refusal is logged, no egg is taken or placed
            m.info("draconix: egg refused: %zu of %d eggs already out", eggs_out.count() + size_t(egg_placing), tuning.eggs_out_max);
            return 0;
        }
        KyubuCreature p = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(p) != KY_OK || m.creature_get(p, info) != KY_OK) return 0;
        KyubuCreatureState st = {};
        st.size = sizeof st;
        float box_z = 0.0f;
        if (m.api()->creature_state_get(m.handle(), p, &st) == KY_OK) box_z = st.box[2];
        dragon::egg::PlaceMsg msg = {};
        dragon::spawn_point(info.pos, info.body_yaw, kEggAhead, msg.pos);   // in front of the player, on the player's feet (inside the player the egg cannot be seen)
        msg.pos[2] -= int64_t(box_z * 0.5f * 65536.0f);
        msg.yaw = info.body_yaw;
        msg.variant = variant;
        const KyubuResult r = m.send(dragon::egg::kPlaceChannel, KY_CONN_SERVER, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&msg), sizeof msg));
        m.info("draconix: egg used: %s at %.1f %.1f %.1f -> %d", variant ? "black" : "red", double(msg.pos[0]) / 65536.0, double(msg.pos[1]) / 65536.0,
               double(msg.pos[2]) / 65536.0, int(r));
        if (r != KY_OK) return 0;
        egg_player_name = read_player_name();
        ++egg_placing;
        egg_placing_frames = 0;
        return 1;
    }

    // The one-piece body of an egg colour, made when it is first needed (0 when its model is not loaded yet).
    KyubuBody egg_body_for(uint8_t v) {
        const uint32_t slot = m.model_slot(v ? dragon::egg::kModelBlack : dragon::egg::kModelRed);
        if (slot == 0xFFFFFFFFu) return 0;
        if (egg_body[v] && egg_body_slot[v] == slot) return egg_body[v];
        const std::string rig = dragon::egg::rig_text(v ? dragon::egg::kFileBlack : dragon::egg::kFileRed);
        const KyubuBodyPiece piece = {"egg_m", slot};
        const KyubuBodyClip clip = {"still", dragon::egg::clip_text()};
        KyubuBodyDesc d = {};
        d.name = v ? "black_dragon_egg" : "dragon_egg";
        d.rig_text = rig.c_str();
        d.piece_count = 1;
        d.pieces = &piece;
        d.clip_count = 1;
        d.clips = &clip;
        char why[512] = {};
        KyubuBody out = 0;
        const KyubuResult r = m.body_define(d, &out, why, sizeof why);
        m.info("draconix: body_define %s -> %d %s", d.name, int(r), why);
        egg_body[v] = r == KY_OK ? out : 0;
        egg_body_slot[v] = slot;
        return egg_body[v];
    }

    void flakes_spawn(const KyubuCreatureInfo& at, uint8_t variant, const dragon::egg::FlakeShape& shape, uint32_t seed, float floor_below = dragon::egg::kBox[2] * 0.5f,
                      float spread = 0.6f, float height = 0.8f) {
        if (!flakes_asked) {
            flakes_asked = true;
            uint32_t v = 0;
            if (m.api()->get_interface(EM_FLAKES_INTERFACE, EM_FLAKES_VERSION, reinterpret_cast<void**>(&flakes), &v) != KY_OK) flakes = nullptr;
            m.info("draconix: egg flakes: EMTweaks %s", flakes ? "yes" : "NO");
        }
        if (!flakes) return;
        EmFlakesDef d = {};
        d.size = sizeof d;
        d.flags = EM_FLAKES_FLOOR;
        for (int k = 0; k < 3; ++k) d.pos[k] = at.pos[k];
        d.floor_z = at.pos[2] - int64_t(floor_below * 65536.0f);
        d.extent[0] = d.extent[1] = spread;
        d.extent[2] = height;
        d.count = shape.count;
        const dragon::egg::Palette& pal = dragon::egg::palette_of(variant);
        d.color_count = 5;
        for (int c = 0; c < 5; ++c)
            for (int k = 0; k < 3; ++k) d.colors[c][k] = pal.rgb[c][k];
        d.speed = shape.speed;
        d.life = shape.life;
        d.seed = shape.seed + seed * 7919u;
        const uint32_t id = flakes->spawn(&d);
        m.info("draconix: egg flakes %u pieces -> effect %u", unsigned(shape.count), unsigned(id));
    }

    // Plays a file of the sound archive at the camera, at the game's sound option. Main thread.
    KyubuResult sound_out(const char* file, float volume, float pitch) const {
        KyubuSound s = {};
        s.volume = std::min(volume, KY_SOUND_VOLUME_MAX);
        s.pitch = std::min(pitch, KY_SOUND_PITCH_MAX);
        return m.sound_play(file, s);
    }

    // An egg's sound, heard by the local player by the distance as a dragon's is (sound.hpp), at its own pitch.
    void play_egg_sound(const KyubuCreatureInfo& info, const char* file) {
        const float v = heard(info.pos);
        const int r = v > 0.0f ? int(sound_out(file, v, 1.0f)) : -1;
        m.info("draconix: sound %s of egg %lld volume %.2f -> %s", file, (long long)info.id, v, r == KY_OK ? "played" : r < 0 && v <= 0.0f ? "too far" : r == KY_E_NOT_FOUND ? "NOT LOADED" : "no engine");
    }

    ClientEgg* client_egg(int64_t id) {
        for (ClientEgg& e : client_eggs)
            if (e.id == id) return &e;
        return nullptr;
    }

    // The server told of an egg: placed, hit, broken, or refused.
    void egg_news(const dragon::egg::EggMsg& msg) {
        using dragon::egg::What;
        if (msg.what == What::Refused) {
            if (egg_placing > 0) --egg_placing;
            egg_give_back(msg.variant, egg_player_name, "the server side refused it");
            return;
        }
        if (msg.what == What::Placed) {
            if (msg.mine) {
                if (egg_placing > 0) --egg_placing;
                eggs_out.add(msg.id, msg.variant, egg_player_name);
            }
            if (!client_egg(msg.id)) {
                ClientEgg e;
                e.id = msg.id;
                e.variant = msg.variant;
                e.mine = msg.mine != 0;
                client_eggs.push_back(e);
            } else if (msg.mine) {
                client_egg(msg.id)->mine = true;
            }
            return;
        }
        ClientEgg* e = client_egg(msg.id);
        KyubuCreature c = 0;
        KyubuCreatureInfo info = {};
        const bool seen = e && m.creature_find(msg.id, c) == KY_OK && m.creature_get(c, info) == KY_OK;
        if (msg.what == What::Hit) {
            if (!e) return;
            e->clock.hit(msg.hits);
            m.info("draconix: egg %lld hit %u", (long long)msg.id, unsigned(msg.hits));
            if (seen) {
                flakes_spawn(info, e->variant, dragon::egg::kChip, msg.hits);
                play_egg_sound(info, dragon::egg::kHitSound);   // the crack at its own pitch, not changed
            }
            return;
        }
        if (msg.what == What::Broken) {
            eggs_out.broke(msg.id);
            if (!e) return;
            e->broken = true;
            m.info("draconix: egg %lld broken", (long long)msg.id);
            if (seen) {
                flakes_spawn(info, e->variant, dragon::egg::kBurst, msg.hits);
                play_egg_sound(info, dragon::egg::kBreakSound);
                // the game bursts a creature's body into its lit cubes when its hp reaches 0: the body is made too small to see first
                const KyubuBody b = egg_body[e->variant];
                if (b) {
                    m.creature_body_attach(c, b, 1e-4f);
                    m.creature_body_play(c, "still", 0, KY_BODY_LOOP, 0);
                }
            }
        }
    }

    dragon::egg::Wobble tuning_wobble() const {
        dragon::egg::Wobble w;
        w.hz0 = tuning.egg_wobble_hz0;
        w.k = tuning.egg_wobble_k;
        w.deg = tuning.egg_wobble_deg;
        w.seconds = tuning.egg_wobble_s;
        return w;
    }

    // Once per world, when the character is there: the eggs the book owes it.
    void egg_book_given_step() {
        if (egg_book_given) return;
        const std::string name = read_player_name();
        if (name.empty()) return;
        egg_book_given = true;
        egg_book_load();
        const auto owed = egg_book.take(name);
        if (owed.empty()) return;
        KyubuCreature p = 0;
        if (m.creature_player(p) != KY_OK) return;
        for (const auto& o : owed) {
            const KyubuResult r = m.creature_give_item(p, egg_item(o.variant));
            m.info("draconix: owed %s egg given to %s -> %d", o.variant ? "black" : "red", name.c_str(), int(r));
            if (r != KY_OK) egg_book.add(name, o.variant);
        }
        egg_book_save();
    }

    // Every frame (client side): the news, the bodies of new eggs, the wobble, the eggs that left unbroken, the book.
    void egg_frame(double dt) {
        std::vector<dragon::egg::EggMsg> inbox;
        {
            std::lock_guard<std::mutex> lock(egg_mu);
            inbox.swap(egg_inbox);
        }
        for (const dragon::egg::EggMsg& msg : inbox) egg_news(msg);
        std::vector<dragon::egg::HatchMsg> hatch_msgs;
        {
            std::lock_guard<std::mutex> lock(egg_mu);
            hatch_msgs.swap(hatch_inbox);
        }
        for (const dragon::egg::HatchMsg& msg : hatch_msgs) hatch_news(msg);
        hatch_frame();
        if (egg_placing > 0 && ++egg_placing_frames > 600) egg_placing = 0;   // an answer that never came: about 10 s
        for (size_t i = 0; i < client_eggs.size();) {
            ClientEgg& e = client_eggs[i];
            KyubuCreature c = 0;
            KyubuCreatureInfo info = {};
            if (m.creature_find(e.id, c) != KY_OK || m.creature_get(c, info) != KY_OK) {
                if (e.attached || ++e.attach_frames > 1800) {   // gone, or never seen in this world (about 30 s)
                    client_eggs.erase(client_eggs.begin() + long(i));
                    continue;
                }
                ++i;
                continue;
            }
            ++i;
            if (!e.attached) {
                const KyubuBody b = egg_body_for(e.variant);
                if (!b) continue;
                KyubuResult r = m.creature_body_attach(c, b, dragon::egg::kBlocksPerVoxel);
                if (r == KY_OK) m.creature_body_fill(c, kBodyFill);
                if (r == KY_OK) r = m.creature_body_play(c, "still", 0, KY_BODY_LOOP, 0);
                m.info("draconix: egg %lld body on (%s) -> %d", (long long)e.id, e.variant ? "black" : "red", int(r));
                e.attached = r == KY_OK;
                continue;
            }
            if (e.broken) continue;
            const float deg = e.clock.step(tuning_wobble(), float(dt));
            const float v[3] = {0.0f, deg, 0.0f};
            m.creature_body_offset(c, 0, 1, v, 0);
        }
        // an egg of this player's that the world no longer has, and that did not break, goes back to the bags
        eggs_out.prune([this](int64_t id) {   // an egg this side has not seen yet (a joined client) is not lost
                           KyubuCreature c = 0;
                           const ClientEgg* ce = client_egg(id);
                           return m.creature_find(id, c) == KY_OK || (ce && !ce->attached);
                       },
                       [this](const dragon::egg::Out::Egg& e) { egg_give_back(e.variant, e.owner, "it left the world unbroken"); });
        egg_book_given_step();
    }

    // The world was left: every egg of this player that was out is owed to its character; the rest is forgotten.
    void egg_world_exit() {
        egg_book_load();
        for (const auto& e : eggs_out.eggs) {
            egg_book.add(e.owner, e.variant);
            m.info("draconix: %s egg owed to %s (the world was left)", e.variant ? "black" : "red", e.owner.c_str());
        }
        if (!eggs_out.eggs.empty()) egg_book_save();
        eggs_out.eggs.clear();
        client_eggs.clear();
        egg_placing = 0;
        egg_book_given = false;
        client_hatches.clear();
        std::lock_guard<std::mutex> lock(egg_mu);
        egg_inbox.clear();
        hatch_inbox.clear();
    }

    void natural_dragon(const KyubuStructureBuiltData& d, const dragon::den::Plan& p) {
        {
            std::lock_guard<std::mutex> lock(natural_mu);
            for (const auto& a : natural_anchors)
                if (a[0] == d.anchor[0] && a[1] == d.anchor[1] && a[2] == d.anchor[2]) return;
            natural_anchors.push_back({d.anchor[0], d.anchor[1], d.anchor[2]});
        }
        KyubuWorldgenSite site = {};
        site.size = sizeof site;
        int level = 1;
        if (m.worldgen_site(&site) == KY_OK && site.cell_level > 0) level = site.cell_level;
        NaturalDragon n;
        n.req.variant = uint8_t(p.black ? dragon::Variant::Black : dragon::Variant::Red);
        n.req.level = level;
        int32_t spot[3];
        p.dragon_spot(spot);
        for (int k = 0; k < 3; ++k) n.req.pos[k] = int64_t(spot[k]) * 65536 + (k < 2 ? 32768 : 0);
        n.req.yaw = p.yaw_in();
        {
            std::lock_guard<std::mutex> lock(natural_mu);
            natural_queue.push_back(n);
        }
        m.info("draconix: den at %d %d %d: its %s dragon queued at %d %d %d, level %d", d.anchor[0], d.anchor[1], d.anchor[2],
               p.black ? "black" : "red", spot[0], spot[1], spot[2], level);
    }

    // Makes the den dragons a player has come near (game thread). Every client hears of them. A spawn the game refuses is tried
    // again half a second later (the zone may still be loading), kNaturalTries at most.
    void spawn_natural(double dt) {
        {
            std::lock_guard<std::mutex> lock(natural_mu);
            if (natural_reset) {
                natural_reset = false;
                den_dragons.clear();
                egg_drops.clear();   // a drop waiting for the old world is not made in the next
                egg_walkers.clear();
                for (Walker& w : walkers) w.den = -1;
            }
            den_dragons.insert(den_dragons.end(), natural_queue.begin(), natural_queue.end());
            natural_queue.clear();
        }
        for (size_t i = 0; i < den_dragons.size(); ++i) {
            NaturalDragon& n = den_dragons[i];
            if (n.live || n.done) continue;
            if (n.wait > 0.0) {
                n.wait -= dt;
                continue;
            }
            const double dist = nearest_player(n.req.pos);
            if (dist < 0.0 || dist > kNaturalNear) continue;
            if (spawn_dragon(n.req, int64_t(KY_CONN_ALL_CLIENTS))) {
                n.live = true;
                n.tries = 0;
                walkers.back().den = int(i);
                continue;
            }
            n.wait = 0.5;
            if (++n.tries >= kNaturalTries) {
                n.done = true;
                m.warn("draconix: a den's dragon was refused %d times: not made", kNaturalTries);
            }
        }
    }

    // The den's lights (client): no model, a point light at each of the nearest den's glows. The tunnel's within kGlowFar blocks
    // past their radius of the player are wanted, the room's and the dragon's while the player is inside the den (inside_den) and
    // kGlowHold seconds after (a light passes through the ground: from outside they would light the land over the den), the
    // dragon's first, then the nearest, at most kGlowWant; a wanted one fades in over kGlowFade seconds, one no longer wanted fades
    // out, and a lit one keeps its place until another is a good deal nearer, so walking along swaps no light at once. At most
    // kGlowLive are alive. The den is looked up again every 120 frames (structure_find), and its layout (make_layout, no cells)
    // only when the nearest den changes. A loader older than the radius of the room's lights takes them at its own most.
    struct DenLight {
        size_t glow = 0;     // its index in den_layout->glows
        uint32_t id = 0;     // its light (0 until spawned)
        float level = 0;     // 0 dark to 1 full
        bool want = true;
    };
    std::unique_ptr<dragon::den::Plan> den_layout;
    std::vector<DenLight> den_lit;
    unsigned den_light_frame = 0;
    std::chrono::steady_clock::time_point den_light_t{};
    bool den_lights_off = false;   // this loader or game build has no lights
    float den_radius_most = 1e9f;  // the loader refused a radius: its own most (64 on an older loader)
    float den_inside_left = 0.0f;  // seconds the room's lights stay wanted

    void den_lights_clear() {
        for (DenLight& l : den_lit)
            if (l.id) m.light_remove(l.id);
        den_lit.clear();
    }

    void den_lights_frame() {
        if (den_lights_off) return;
        const unsigned frame = den_light_frame++;
        if (frame % 3 != 0) return;
        const auto now = std::chrono::steady_clock::now();
        const float dt = den_light_t == std::chrono::steady_clock::time_point{} ? 0.0f
                                                                                 : std::clamp(std::chrono::duration<float>(now - den_light_t).count(), 0.0f, 0.25f);
        den_light_t = now;
        KyubuCreature pl = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(pl) != KY_OK || m.creature_get(pl, info) != KY_OK) {
            den_lights_clear();
            den_layout.reset();
            return;
        }
        const double px = double(info.pos[0]) / 65536.0, py = double(info.pos[1]) / 65536.0, pz = double(info.pos[2]) / 65536.0;
        const KyubuApi* api = m.api();
        if (frame % 120 == 0 && api->size >= offsetof(KyubuApi, structure_find) + sizeof(void*)) {
            KyubuStructureInstance found[4] = {};
            for (auto& f : found) f.size = sizeof f;
            uint32_t count = 0;
            const KyubuStructureInstance* nearest = nullptr;
            if (api->structure_find(m.handle(), kDenId, int32_t(std::floor(px)), int32_t(std::floor(py)), dragon::den::kReach + 64, found, 4, &count) == KY_OK)
                for (uint32_t i = 0; i < std::min<uint32_t>(count, 4) && !nearest; ++i)
                    if (!(found[i].flags & KY_INSTANCE_UNCHECKED)) nearest = &found[i];
            if (!nearest) {
                den_lights_clear();
                den_layout.reset();
            } else if (!den_layout || den_layout->anchor[0] != nearest->anchor[0] || den_layout->anchor[1] != nearest->anchor[1] ||
                       den_layout->anchor[2] != nearest->anchor[2]) {
                den_lights_clear();
                den_layout = std::make_unique<dragon::den::Plan>(dragon::den::make_layout(nearest->anchor[0], nearest->anchor[1], nearest->anchor[2]));
                coins_ensure(nearest->anchor[0], nearest->anchor[1], nearest->anchor[2]);
                m.info("draconix: den lights: den at %d %d %d, %zu lights", nearest->anchor[0], nearest->anchor[1], nearest->anchor[2],
                       den_layout->glows.size());
            }
        }
        if (!den_layout) {
            den_lights_clear();
            return;
        }
        // inside the den? (the player's place in the den's frame)
        {
            const double ox = px - double(den_layout->anchor[0]), oy = py - double(den_layout->anchor[1]), lz = pz - double(den_layout->anchor[2]);
            double lu = ox, lv = oy;
            switch (den_layout->rot & 3) {
                case 1: lu = oy, lv = -ox; break;
                case 2: lu = -ox, lv = -oy; break;
                case 3: lu = -oy, lv = ox; break;
                default: break;
            }
            if (dragon::den::inside_den(*den_layout, lu, lv, lz)) den_inside_left = dragon::den::kGlowHold;
            else den_inside_left = std::max(0.0f, den_inside_left - dt);
        }
        // the wanted glows: the dragon's, then the nearest in reach, a lit one counted as if 15% nearer
        const auto& glows = den_layout->glows;
        std::vector<std::pair<double, size_t>> closest;
        for (size_t i = 0; i < glows.size(); ++i) {
            const dragon::den::Glow& g = glows[i];
            const double dx = g.pos[0] - px, dy = g.pos[1] - py, dz = g.pos[2] - pz;
            double d2 = dx * dx + dy * dy + dz * dz;
            if (g.kind == dragon::den::GlowTunnel) {
                const double reach = double(g.radius) + double(dragon::den::kGlowFar);
                if (d2 >= reach * reach) continue;
            } else if (den_inside_left <= 0.0f) {
                continue;
            }
            if (std::any_of(den_lit.begin(), den_lit.end(), [&](const DenLight& l) { return l.glow == i && l.want; })) d2 *= 0.72;
            if (g.kind == dragon::den::GlowDragon) d2 = -1.0;
            closest.push_back({d2, i});
        }
        std::sort(closest.begin(), closest.end());
        if (closest.size() > size_t(dragon::den::kGlowWant)) closest.resize(size_t(dragon::den::kGlowWant));
        for (DenLight& l : den_lit)
            l.want = std::any_of(closest.begin(), closest.end(), [&](const std::pair<double, size_t>& c) { return c.second == l.glow; });
        for (const auto& c : closest)
            if (den_lit.size() < size_t(dragon::den::kGlowLive) &&
                std::none_of(den_lit.begin(), den_lit.end(), [&](const DenLight& l) { return l.glow == c.second; })) {
                DenLight l;
                l.glow = c.second;
                den_lit.push_back(l);
            }
        // fade, then light or end each
        for (size_t k = 0; k < den_lit.size();) {
            DenLight& l = den_lit[k];
            l.level = std::clamp(l.level + (l.want ? dt : -dt) / dragon::den::kGlowFade, 0.0f, 1.0f);
            if (!l.want && l.level <= 0.0f) {
                if (l.id) m.light_remove(l.id);
                den_lit.erase(den_lit.begin() + ptrdiff_t(k));
                continue;
            }
            const dragon::den::Glow& g = glows[l.glow];
            const float s = dragon::den::smooth(l.level);
            KyubuLight kl = {};
            for (int c = 0; c < 3; ++c) kl.pos[c] = int64_t(std::llround(g.pos[c] * 65536.0)), kl.color[c] = g.color[c] * s;
            kl.radius = std::min(g.radius, den_radius_most);
            KyubuResult r = l.id ? m.light_set(l.id, kl) : KY_E_NOT_FOUND;
            if (r == KY_E_NOT_FOUND) r = m.light_spawn(kl, &l.id);
            if (r == KY_E_INVALID_ARG && den_radius_most > 64.0f) {
                m.warn("draconix: this loader takes no light radius over 64 blocks: the den's room lights reach 64, not %g", double(g.radius));
                den_radius_most = 64.0f;
                kl.radius = std::min(g.radius, den_radius_most);
                r = l.id ? m.light_set(l.id, kl) : m.light_spawn(kl, &l.id);
            }
            if (r == KY_E_UNAVAILABLE) {
                m.warn("draconix: no lights in this loader or game build: the den stays dark");
                den_lights_off = true;
                den_lights_clear();
                return;
            }
            if (r != KY_OK) l.id = 0;   // KY_E_REFUSED: the loader's 16 are taken by other mods; tried again next time
            ++k;
        }
    }

    // The nearest den's gold shimmers (EMTweaks' metal). The full plan takes too long for a frame, so a worker thread makes it; the
    // set is made here when it is ready, and ended when the den is no longer the nearest.
    EmMetalApi* den_metal = nullptr;
    bool den_metal_asked = false;
    uint32_t den_metal_id = 0;
    bool den_metal_done = false;              // the den at den_metal_at has had its gold marked
    std::array<int32_t, 3> den_metal_at{};
    std::future<std::vector<int32_t>> den_metal_job;
    std::array<int32_t, 3> den_metal_job_at{};

    void den_metal_mark(const std::vector<int32_t>& gold, const std::array<int32_t, 3>& at) {
        den_metal_done = true;
        den_metal_at = at;
        if (gold.empty()) return;
        std::vector<EmMetalBlock> blocks;
        blocks.reserve(gold.size() / 3);
        for (size_t i = 0; i + 2 < gold.size(); i += 3) blocks.push_back({gold[i], gold[i + 1], gold[i + 2]});
        if (blocks.size() > EM_METAL_COUNT_MAX) {
            m.warn("draconix: den gold: %zu blocks, only the first %u shimmer", blocks.size(), EM_METAL_COUNT_MAX);
            blocks.resize(EM_METAL_COUNT_MAX);
        }
        EmMetalDef d{};
        d.size = sizeof d;
        d.blocks = blocks.data();
        d.count = uint32_t(blocks.size());
        den_metal_id = den_metal->add(&d);
        m.info("draconix: den gold: %u block(s) marked as metal at den %d %d %d (set %u)", d.count, at[0], at[1], at[2], den_metal_id);
    }

    void den_metal_frame() {
        if (!den_metal_asked) {
            den_metal_asked = true;
            uint32_t version = 0;
            if (m.api()->get_interface(EM_METAL_INTERFACE, EM_METAL_VERSION, reinterpret_cast<void**>(&den_metal), &version) != KY_OK) {
                den_metal = nullptr;
                m.warn("draconix: this EMTweaks has no metal: the den's gold is not marked");
            }
        }
        if (!den_metal) return;
        const bool want = den_layout && !den_layout->refused;
        std::array<int32_t, 3> at{};
        if (want) at = {den_layout->anchor[0], den_layout->anchor[1], den_layout->anchor[2]};
        if (den_metal_job.valid() && den_metal_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const std::vector<int32_t> gold = den_metal_job.get();
            if (want && den_metal_job_at == at && !(den_metal_done && den_metal_at == at)) den_metal_mark(gold, at);
        }
        if (den_metal_done && (!want || den_metal_at != at)) {
            if (den_metal_id) den_metal->remove(den_metal_id);
            den_metal_id = 0;
            den_metal_done = false;
        }
        if (!want || den_metal_done || den_metal_job.valid()) return;
        den_metal_job_at = at;
        den_metal_job = std::async(std::launch::async, [at] { return dragon::den::gold_blocks(*den_plan(at[0], at[1], at[2])); });
    }

    static void KYUBU_CALL on_den_command(const char* args, KyubuPrintFn print, void* ctx, void* user) {
        if (!static_cast<Draconix*>(user)->dev_commands()) {
            print_to(print, ctx, kDevCommandsOff);
            return;
        }
        static_cast<Draconix*>(user)->den_command(args ? args : "", print, ctx);
    }

    // `den [list]`: the dens within 4,096 blocks, numbered. `den visit <n> [room]`: the player high over the n-th den of the last
    // list's (its hood, or its room's centre), so the zones round it are made, whatever the
    // region's state. `den go`: onto the nearest den's floor, on the room's south side (a new world's camera looks north, so the
    // room is in view). `den dragon [red|black] [level]`: the server side spawns a sleeping dragon at
    // the nearest den's centre, facing the cave that leads in, of the den's own type unless one is named.
    void den_command(const std::string& a, KyubuPrintFn print, void* ctx) {
        std::istringstream in(a);
        std::string word;
        in >> word;
        KyubuCreature pl = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(pl) != KY_OK || m.creature_get(pl, info) != KY_OK) {
            print_to(print, ctx, "no player yet: enter a world first");
            return;
        }
        const KyubuApi* api = m.api();
        if (api->size < offsetof(KyubuApi, structure_find) + sizeof(void*)) {
            print_to(print, ctx, "this loader has no structures");
            return;
        }
        const int32_t px = int32_t(floor_block(info.pos[0])), py = int32_t(floor_block(info.pos[1]));
        KyubuStructureInstance found[16] = {};
        for (auto& f : found) f.size = sizeof f;
        uint32_t count = 0;
        const KyubuResult r = api->structure_find(m.handle(), kDenId, px, py, 4096, found, 16, &count);
        if (r != KY_OK) {
            print_to(print, ctx, "structure_find failed (" + std::to_string(int(r)) + ")");
            return;
        }
        const KyubuStructureInstance* nearest = nullptr;
        for (uint32_t i = 0; i < std::min<uint32_t>(count, 16) && !nearest; ++i)
            if (!(found[i].flags & KY_INSTANCE_UNCHECKED)) nearest = &found[i];
        if (word.empty() || word == "list") {
            char line[160];
            den_listed.clear();
            for (uint32_t i = 0; i < std::min<uint32_t>(count, 16); ++i) {
                const KyubuStructureInstance& f = found[i];
                den_listed.push_back({f.anchor[0], f.anchor[1], f.anchor[2]});
                const bool checked = !(f.flags & KY_INSTANCE_UNCHECKED);
                std::snprintf(line, sizeof line, "%u: den at %d %d z %d, %.0f blocks away%s", unsigned(i), f.anchor[0], f.anchor[1], f.anchor[2],
                              std::hypot(double(f.anchor[0] - px), double(f.anchor[1] - py)),
                              checked ? (dragon::den::den_is_black(dragon::den::den_seed(f.anchor[0], f.anchor[1])) ? ", black dragon" : ", red dragon")
                                      : " (not checked yet: its region is not loaded)");
                print_to(print, ctx, line);
            }
            print_to(print, ctx, std::to_string(count) + " den(s) within 4096 blocks; teleport:tp structure " + kDenId + " goes to one's hood");
            return;
        }
        if (word == "visit") {
            // numbered as the last `den list` printed them, wherever the player has gone since
            uint32_t n = 0;
            std::string where;
            if (den_listed.empty()) {
                print_to(print, ctx, "den visit <n> [room]: run den list first");
                return;
            }
            if (!(in >> n) || n >= den_listed.size()) {
                print_to(print, ctx, "den visit <n> [room]: n from 0 to " + std::to_string(den_listed.size() - 1) + " (den list)");
                return;
            }
            in >> where;
            const std::array<int32_t, 3> f = den_listed[n];
            int32_t at[3] = {f[0], f[1], f[2]};
            if (where == "room") {
                const auto p = den_plan(f[0], f[1], f[2]);
                p->world(int(std::lround(p->cu)), int(std::lround(p->cv)), 0, at);
            }
            // high over it: the ground there is not known before its zone is made; the player falls onto it
            const int64_t pos[3] = {int64_t(at[0]) * 65536 + 32768, int64_t(at[1]) * 65536 + 32768, int64_t(f[2] + 80) * 65536};
            const KyubuResult t = m.creature_teleport(pl, pos);
            m.info("draconix: den visit %u%s: den at %d %d %d, player to %d %d %d -> %d", n, where == "room" ? " room" : "", f[0], f[1], f[2],
                   at[0], at[1], f[2] + 80, int(t));
            print_to(print, ctx, t == KY_OK ? "over den " + std::to_string(n) : "cannot move the player (" + std::to_string(int(t)) + ")");
            return;
        }
        if (!nearest) {
            print_to(print, ctx, "no checked den within 4096 blocks");
            return;
        }
        const auto p = den_plan(nearest->anchor[0], nearest->anchor[1], nearest->anchor[2]);
        int32_t centre[3];
        p->world(int(std::lround(p->cu)), int(std::lround(p->cv)), p->floor_at(int(std::lround(p->cu)), int(std::lround(p->cv))) + 1, centre);
        if (word == "go") {
            const float south = (p->rot & 1) ? p->rx : p->ry;   // the room's radius along the world's y
            int u = 0, v = 0, su = 0, sv = 0;
            dragon::den::unturn(p->rot, 0, -int32_t(south * 0.55f), u, v);
            if (!dragon::den::stand_cell(*p, int(std::lround(p->cu)) + u, int(std::lround(p->cv)) + v, su, sv)) {
                print_to(print, ctx, "no free floor found in that den");
                return;
            }
            int32_t at[3];
            p->world(su, sv, p->floor_at(su, sv) + 1, at);
            KyubuBlock floor_b = {}, air_b = {};
            if (m.world_block(at[0], at[1], at[2] - 1, &floor_b) != KY_OK || m.world_block(at[0], at[1], at[2], &air_b) != KY_OK ||
                (floor_b.type & KY_BLOCK_KIND_MASK) == KY_BLOCK_AIR || (air_b.type & KY_BLOCK_KIND_MASK) != KY_BLOCK_AIR) {
                print_to(print, ctx, "the den's room is not made yet here: go near it first (teleport:tp structure " + std::string(kDenId) + ")");
                return;
            }
            const int64_t pos[3] = {int64_t(at[0]) * 65536 + 32768, int64_t(at[1]) * 65536 + 32768, int64_t(at[2]) * 65536};
            const KyubuResult t = m.creature_teleport(pl, pos);
            m.info("draconix: den go: den at %d %d %d, centre %d %d %d, player to %d %d %d -> %d", nearest->anchor[0], nearest->anchor[1],
                   nearest->anchor[2], centre[0], centre[1], centre[2], at[0], at[1], at[2], int(t));
            print_to(print, ctx, t == KY_OK ? "in the den" : "cannot move the player (" + std::to_string(int(t)) + ")");
            return;
        }
        if (word == "dragon") {
            dragon::Variant v = p->black ? dragon::Variant::Black : dragon::Variant::Red;
            int level = info.level;
            for (std::string w; in >> w;) {
                if (w == "red") v = dragon::Variant::Red;
                else if (w == "black") v = dragon::Variant::Black;
                else if (w.find_first_not_of("0123456789") == std::string::npos && w.size() <= 5) level = std::atoi(w.c_str());
            }
            dragon::SpawnRequest req = {};
            req.variant = uint8_t(v);
            req.level = level > 0 ? level : 1;
            for (int k = 0; k < 3; ++k) req.pos[k] = int64_t(centre[k]) * 65536 + (k < 2 ? 32768 : 0);
            req.yaw = p->yaw_in();
            const KyubuResult s = m.send(kSpawnChannel, 0, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&req), sizeof req));
            m.info("draconix: den dragon: %s level %d at %d %d %d yaw %.0f -> %d", v == dragon::Variant::Black ? "black" : "red", req.level,
                   centre[0], centre[1], centre[2], double(req.yaw), int(s));
            print_to(print, ctx, s == KY_OK ? std::string("asked the server side for the den's sleeping dragon") : "cannot reach the server side (" + std::to_string(int(s)) + ")");
            return;
        }
        print_to(print, ctx, "usage: den [list] | den go | den dragon [red|black] [level]");
    }

    static void KYUBU_CALL on_command(const char* args, KyubuPrintFn print, void* ctx, void* user) {
        auto* self = static_cast<Draconix*>(user);
        dragon::Variant v;
        int level;
        std::string why;
        const std::string a = args ? args : "";
        if (!self->dev_commands()) {
            print_to(print, ctx, kDevCommandsOff);
            return;
        }
        if (a.rfind("tp", 0) == 0) {
            self->tp_command(a, print, ctx);
            return;
        }
        if (a.rfind("fly ", 0) == 0) {
            self->fly_command(a, print, ctx);
            return;
        }
        if (a.rfind("ground", 0) == 0) {
            self->ground_command(a, print, ctx);
            return;
        }
        if (a.rfind("pets", 0) == 0) {
            self->pets_command(a, print, ctx);
            return;
        }
        if (a.rfind("seat", 0) == 0) {   // `dragon seat [voxels]`: how many of the pet's voxels the rider sits lower than the game's seat (for testing the look)
            double voxels = double(self->tuning.ride_drop);
            std::sscanf(a.c_str(), "seat %lf", &voxels);
            self->tuning.ride_drop = float(voxels);
            print_to(print, ctx, "the rider sits " + std::to_string(voxels) + " voxels lower than the game's seat");
            return;
        }
        if (a.rfind("egg use", 0) == 0) {   // `dragon egg use [red|black]`, for testing: the egg's own use callback without the bags
            KyubuItemUse use = {};
            use.size = sizeof use;
            use.type = dragon::egg::kItemType;
            use.sub_type = dragon::egg::sub_type_of(a.find("black") != std::string::npos ? 1 : 0);
            use.material = dragon::egg::kMaterial;
            use.level = 1;
            use.count = 1;
            const int32_t took = self->use_egg(use);
            print_to(print, ctx, took ? std::string("egg used (no bag item taken)") : std::string("egg not used"));
            return;
        }
        if (a.rfind("egg give", 0) == 0) {   // `dragon egg give [red|black]`, for testing: one egg into the player's bags
            KyubuCreature pl = 0;
            const uint8_t variant = a.find("black") != std::string::npos ? 1 : 0;
            const KyubuResult r = self->m.creature_player(pl) == KY_OK ? self->m.creature_give_item(pl, self->egg_item(variant)) : KY_E_NOT_FOUND;
            print_to(print, ctx, r == KY_OK ? std::string(variant ? "gave a black dragon egg" : "gave a red dragon egg") : "cannot give the egg (" + std::to_string(int(r)) + ")");
            return;
        }
        for (const char* word : {"walk", "gallop", "back", "stop", "brain", "only", "hurt", "egg"})
            if (a.rfind(word, 0) == 0) {
                self->walk_command(a, print, ctx);
                return;
            }
        int wake = 0;
        if (!dragon::parse_spawn(a, v, level, why, &wake)) {
            print_to(print, ctx, why);
            return;
        }
        KyubuCreature p = 0;
        KyubuCreatureInfo info = {};
        if (self->m.creature_player(p) != KY_OK || self->m.creature_get(p, info) != KY_OK) {
            print_to(print, ctx, "no player yet: enter a world first");
            return;
        }
        dragon::SpawnRequest req = {};
        req.variant = uint8_t(v);
        req.wake_players = uint8_t(wake);
        req.level = level > 0 ? level : info.level;
        dragon::spawn_point(info.pos, info.body_yaw, self->tuning.spawn_distance, req.pos);
        req.yaw = info.body_yaw + 180.0f;   // facing the player
        const KyubuResult r = self->m.send(kSpawnChannel, 0, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&req), sizeof req));
        print_to(print, ctx, r == KY_OK ? std::string("asked the server side for a sleeping dragon") : "cannot reach the server side (" + std::to_string(int(r)) + ")");
    }

    // `dragon tp <dx> <dy>`, for testing: moves the player by that many blocks (east, north) onto the ground there, to put the player
    // in and out of the dragon's reach without steering a walk. `dragon tp to <blocks>` moves the player to that many blocks from the
    // nearest dragon wearing the body, on the line from it to the player (a spawn is made ahead of where the player faces). With no
    // dragon left it is from where the last one was (a killed dragon drops its egg there).
    void tp_command(const std::string& a, KyubuPrintFn print, void* ctx) {
        double dx = 0, dy = 0, to = 0;
        KyubuCreature p = 0;
        KyubuCreatureInfo info = {};
        const bool toward = std::sscanf(a.c_str(), "tp to %lf", &to) == 1;
        if (!toward && std::sscanf(a.c_str(), "tp %lf %lf", &dx, &dy) < 2) {
            print_to(print, ctx, "usage: dragon tp <dx> <dy> (blocks from you, east and north) | dragon tp to <blocks> (from the nearest dragon)");
            return;
        }
        if (m.creature_player(p) != KY_OK || m.creature_get(p, info) != KY_OK) {
            print_to(print, ctx, "no player yet: enter a world first");
            return;
        }
        if (toward) {
            double best = -1, ox = 0, oy = 0;
            for (const ClientDragon& d : dragons) {
                KyubuCreature c = 0;
                KyubuCreatureInfo di = {};
                if (m.creature_find(d.id, c) != KY_OK || m.creature_get(c, di) != KY_OK) continue;
                const double ex = double(info.pos[0] - di.pos[0]) / 65536.0, ey = double(info.pos[1] - di.pos[1]) / 65536.0;
                const double dist = std::sqrt(ex * ex + ey * ey);
                if (best < 0 || dist < best) best = dist, ox = ex, oy = ey;
            }
            const bool gone = best < 0 && gone_at[2] > 0.0;   // none left: where the last one was (a killed dragon's egg drops there)
            if (gone) {
                ox = double(info.pos[0]) / 65536.0 - gone_at[0];
                oy = double(info.pos[1]) / 65536.0 - gone_at[1];
                best = std::sqrt(ox * ox + oy * oy);
            }
            if (best < 0) {
                print_to(print, ctx, "no dragon here");
                return;
            }
            const double ux = best > 0.01 ? ox / best : 0.0, uy = best > 0.01 ? oy / best : -1.0;   // from the dragon toward the player
            dx = ux * to - ox;
            dy = uy * to - oy;
            m.info("draconix: tp to %.1f blocks from %s (it is %.1f away)", to, gone ? "where the last dragon was" : "the nearest dragon", best);
        }
        int64_t pos[3] = {info.pos[0] + int64_t(dx * 65536.0), info.pos[1] + int64_t(dy * 65536.0), info.pos[2] + 30 * 65536};
        const int32_t bx = int32_t(floor_block(pos[0])), by = int32_t(floor_block(pos[1])), bz = int32_t(floor_block(info.pos[2]));
        for (int dz = 60; dz >= -60; --dz) {   // the first block down that is not air, water or leaves
            KyubuBlock b = {};
            if (m.world_block(bx, by, bz + dz, &b) != KY_OK) break;
            const unsigned kind = b.type & KY_BLOCK_KIND_MASK;
            if (kind != KY_BLOCK_AIR && kind != KY_BLOCK_WATER && kind != 8u) {
                pos[2] = int64_t(bz + dz + 3) * 65536;
                break;
            }
        }
        const KyubuResult r = m.creature_teleport(p, pos);
        m.info("draconix: player moved by %.1f %.1f to z %.1f -> %d", dx, dy, double(pos[2]) / 65536.0, int(r));
        print_to(print, ctx, r == KY_OK ? std::string("moved") : "cannot move the player (" + std::to_string(int(r)) + ")");
    }

    void walk_command(const std::string& a, KyubuPrintFn print, void* ctx) {
        dragon::WalkRequest w = {};
        if (a.rfind("stop", 0) == 0) {
            w.what = dragon::WalkRequest::Stop;
        } else if (a.rfind("brain", 0) == 0) {
            w.what = dragon::WalkRequest::Brain;
            w.reserved[0] = a.find("off") == std::string::npos ? 1 : 0;
        } else if (a.rfind("only", 0) == 0) {
            w.what = dragon::WalkRequest::Only;
            w.reserved[0] = a.find("bite") != std::string::npos ? 1 : a.find("flame") != std::string::npos ? 2 : a.find("leap") != std::string::npos ? 3 : 0;
        } else if (a.rfind("hurt", 0) == 0) {
            double percent = 10.0;
            std::sscanf(a.c_str(), "hurt %lf", &percent);
            w.what = dragon::WalkRequest::Hurt;
            w.back = float(percent / 100.0);
        } else if (a.rfind("egg", 0) == 0) {   // `dragon egg [chance]`: the share of kills that drop an egg (the default 0.20; 1 for a test)
            double chance = dragon::Tuning().egg_chance;
            std::sscanf(a.c_str(), "egg %lf", &chance);
            w.what = dragon::WalkRequest::EggChance;
            w.back = float(chance);
        } else if (a.rfind("back", 0) == 0) {
            double blocks = 4.0;
            std::sscanf(a.c_str(), "back %lf", &blocks);
            w.what = dragon::WalkRequest::Back;
            w.back = float(blocks);
        } else {
            double dx = 0, dy = 0;
            const bool gallop = a.rfind("gallop", 0) == 0;
            if (std::sscanf(a.c_str(), gallop ? "gallop %lf %lf" : "walk %lf %lf", &dx, &dy) < 2) {
                print_to(print, ctx, "usage: dragon walk|gallop <dx> <dy> (blocks from you, east and north) | dragon back [blocks] | dragon stop");
                return;
            }
            w.what = gallop ? dragon::WalkRequest::Gallop : dragon::WalkRequest::Walk;
            KyubuCreature p = 0;
            KyubuCreatureInfo info = {};
            if (m.creature_player(p) != KY_OK || m.creature_get(p, info) != KY_OK) {
                print_to(print, ctx, "no player yet: enter a world first");
                return;
            }
            w.goal[0] = double(info.pos[0]) / 65536.0 + dx;
            w.goal[1] = double(info.pos[1]) / 65536.0 + dy;
        }
        const KyubuResult r = m.send(kWalkChannel, 0, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&w), sizeof w));
        print_to(print, ctx, r == KY_OK ? std::string("told the server side") : "cannot reach the server side (" + std::to_string(int(r)) + ")");
    }

    static void KYUBU_CALL on_state(uint32_t, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        state::StateMsg msg = {};
        if (len < sizeof msg) return;
        std::memcpy(&msg, data, sizeof msg);
        if (!state::valid(msg)) return;
        for (ClientDragon& d : self->dragons)
            if (d.id == msg.id) {
                d.st = msg;
                d.has_state = true;
                return;
            }
        for (state::StateMsg& t : self->told)   // told before the body is on: kept for attach_pending
            if (t.id == msg.id) {
                t = msg;
                return;
            }
        if (self->told.size() < 64) self->told.push_back(msg);
    }

    // ---- client: the black dragon's slam circles, as the server side lists them (slam_circle.hpp)
    struct ShownCircle {
        uint32_t serial = 0;
        int64_t pos[3] = {0, 0, 0};
        uint32_t id = 0;   // EMTweaks', 0 when it was refused
    };
    struct ShownCircles {
        int64_t dragon = 0;
        float untold_s = 0, ember_left = 0;
        std::vector<ShownCircle> circles;
    };
    std::vector<ShownCircles> shown_circles;
    std::mutex circles_mu;   // the world is left on another thread

    static void KYUBU_CALL on_circles(uint32_t, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        dragon::slam_circle::Head h = {};
        std::vector<dragon::slam_circle::Spot> spots;
        if (!self->fx || !dragon::slam_circle::unpack(data, len, h, spots)) return;
        std::lock_guard<std::mutex> lock(self->circles_mu);
        size_t at = 0;
        while (at < self->shown_circles.size() && self->shown_circles[at].dragon != h.id) ++at;
        if (at == self->shown_circles.size()) {
            if (!h.count || at >= 16) return;
            self->shown_circles.push_back({});
            self->shown_circles[at].dragon = h.id;
        }
        ShownCircles& s = self->shown_circles[at];
        s.untold_s = 0.0f;
        for (size_t i = 0; i < s.circles.size();) {   // the ones no longer listed fade out
            const uint32_t n = s.circles[i].serial - h.first;
            if (n < h.count && std::memcmp(s.circles[i].pos, spots[n].pos, sizeof spots[n].pos) == 0) {
                ++i;
                continue;
            }
            self->fx->slam_circle_end(s.circles[i].id);
            s.circles.erase(s.circles.begin() + long(i));
        }
        for (uint32_t n = 0; n < h.count; ++n) {
            size_t k = 0;
            while (k < s.circles.size() && s.circles[k].serial != h.first + n) ++k;
            if (k == s.circles.size()) {
                s.circles.push_back({});
                s.circles[k].serial = h.first + n;
                std::memcpy(s.circles[k].pos, spots[n].pos, sizeof spots[n].pos);
            } else if (s.circles[k].id) {
                continue;
            }
            // new, or refused before (EMTweaks keeps 16 circles of all mods): tried again each time the list is told
            s.circles[k].id = self->fx->slam_circle(s.circles[k].pos);
            if (s.circles[k].id)
                self->m.info("draconix: slam circle %u of dragon %lld shown -> %u", unsigned(h.first + n), (long long)h.id, unsigned(s.circles[k].id));
        }
        if (s.circles.empty()) self->shown_circles.erase(self->shown_circles.begin() + long(at));
    }

    void circles_clear() {
        std::lock_guard<std::mutex> lock(circles_mu);
        if (fx)
            for (const ShownCircles& s : shown_circles)
                for (const ShownCircle& c : s.circles) fx->slam_circle_end(c.id);
        shown_circles.clear();
    }

    void circles_frame(float dt) {
        if (!fx) return;
        std::lock_guard<std::mutex> lock(circles_mu);
        for (size_t i = 0; i < shown_circles.size();) {
            ShownCircles& s = shown_circles[i];
            s.untold_s += dt;
            if (s.untold_s > dragon::slam_circle::kForgetS) {   // the server side is gone, or no longer tells of it
                for (const ShownCircle& c : s.circles) fx->slam_circle_end(c.id);
                shown_circles.erase(shown_circles.begin() + long(i));
                continue;
            }
            if ((s.ember_left -= dt) <= 0.0f) {
                s.ember_left = 0.3f;
                for (const ShownCircle& c : s.circles)
                    if (c.id) fx->slam_circle_ember(c.pos);
            }
            ++i;
        }
    }

    static void KYUBU_CALL on_spawned(uint32_t, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        dragon::SpawnReply rep = {};
        if (len < sizeof rep) return;
        std::memcpy(&rep, data, sizeof rep);
        if (!rep.ok) {
            self->m.warn("draconix: the server side did not spawn the dragon");
            return;
        }
        for (ClientDragon& d : self->dragons)   // a den's dragon is announced again every second
            if (d.id == rep.id) {
                if (rep.full_hp > d.full_hp) d.full_hp = rep.full_hp;
                return;
            }
        for (Pending& p : self->pending)
            if (p.id == rep.id) {
                if (rep.full_hp > p.full_hp) p.full_hp = rep.full_hp;
                return;
            }
        Pending np{rep.id, rep.variant};
        np.full_hp = rep.full_hp;
        self->pending.push_back(np);
        self->m.info("draconix: %s %lld spawned, waiting for it in this World", rep.variant ? "black dragon" : "dragon", (long long)rep.id);
    }

    void attach_pending() {
        for (size_t i = 0; i < pending.size();) {
            const uint8_t variant = pending[i].variant == uint8_t(dragon::Variant::Black) ? 1 : 0;
            KyubuCreature c = 0;
            const int ready = body_state(boss_body(variant));
            if (ready > 0) {   // its body is still being made: the wait does not count against the dragon
                ++i;
                continue;
            }
            if (ready < 0 || m.creature_find(pending[i].id, c) != KY_OK) {
                if (++pending[i].frames >= kPendingFrames) pending.erase(pending.begin() + long(i));   // a late announcement of a dragon now gone
                else ++i;
                continue;
            }
            KyubuCreatureInfo seen = {};
            if (m.creature_get(c, seen) != KY_OK || seen.entity_type != dragon::kEntityTypeDragon) {   // its id went to another creature
                pending.erase(pending.begin() + long(i));
                continue;
            }
            KyubuResult r = m.creature_body_attach(c, body[boss_body(variant)], tuning.scale);
            if (r == KY_OK) m.creature_body_fill(c, kBodyFill);   // an older loader has none: the body keeps the game's lighting
            if (r == KY_OK) r = m.creature_body_play(c, "sleep", 0, KY_BODY_LOOP, 0);
            m.info("draconix: %s body on dragon %lld, sleeping -> %d", variant ? "black" : "red", (long long)pending[i].id, int(r));
            if (r == KY_OK) {
                ClientDragon d;
                d.id = pending[i].id;
                d.variant = variant;
                d.full_hp = pending[i].full_hp;
                d.hp_most = pending[i].full_hp;
                for (size_t k = 0; k < told.size(); ++k)
                    if (told[k].id == d.id) {
                        d.st = told[k];
                        d.has_state = true;
                        told.erase(told.begin() + long(k));
                        break;
                    }
                dragons.push_back(d);
            }
            pending.erase(pending.begin() + long(i));
        }
    }

    // The creatures of this side's World whose hostile type is a bit of `mask` (0: all), by ascending id; empty with no world.
    std::vector<KyubuCreature> creatures(uint32_t mask) const {
        KyubuCreatureQuery q = {};
        q.size = sizeof q;
        q.hostile_mask = mask;
        std::vector<KyubuCreature> out(kMaxListed);
        uint32_t n = 0;
        if (m.creature_list(&q, out.data(), kMaxListed, &n) != KY_OK) n = 0;
        out.resize(std::min(n, kMaxListed));
        return out;
    }

    // The creature with the game id `id` on this side: its handle and what creature_get says of it.
    bool creature_by_id(int64_t id, KyubuCreature& c, KyubuCreatureInfo& info) const {
        return m.creature_find(id, c) == KY_OK && m.creature_get(c, info) == KY_OK;
    }

    bool state_of(KyubuCreature c, KyubuCreatureState& st) const {
        st = {};
        st.size = sizeof st;
        return m.creature_state_get(c, &st) == KY_OK;
    }

    KyubuResult set_hp(KyubuCreature c, float hp) const {
        KyubuCreatureState w = {};
        w.size = sizeof w;
        w.fields = KY_STATE_HP;
        w.hp = hp;
        return m.creature_state_set(c, &w);
    }

    std::string name_of(KyubuCreature c) const {
        char name[17] = {};
        if (m.creature_name_get(c, name, sizeof name) != KY_OK) return "";
        return name;
    }

    // The block of this side's World at block coordinates: its kind (KY_BLOCK_KIND_MASK), or -1 where no zone is loaded.
    int block_kind(int64_t x, int64_t y, int64_t z) const {
        KyubuBlock b = {};
        if (m.world_block(int32_t(x), int32_t(y), int32_t(z), &b) != KY_OK) return -1;
        return b.type & KY_BLOCK_KIND_MASK;
    }

    // ---- client, every frame: each dragon's clip, walk rate, look-at and effects
    // The frame's length in seconds (the loader gives milliseconds); 1/60 when the frame carries none.
    static double frame_dt(KyubuEvent& e) {
        double dt = 1.0 / 60.0;
        if (e.data && e.data_size >= sizeof(KyubuFrameData) && !dragon::walk::gait_dt(static_cast<KyubuFrameData*>(e.data)->dt, dt)) return 0.0;
        return dt;
    }

    void body_frame(KyubuEvent& e) {
        double dt = 1.0 / 60.0;
        if (e.data && e.data_size >= sizeof(KyubuFrameData) && !dragon::walk::gait_dt(static_cast<KyubuFrameData*>(e.data)->dt, dt)) return;   // the loader gives milliseconds
        if (fx) fx->frame(float(dt));
        ground_frame(dt);
        music_want = false;
        for (size_t i = 0; i < dragons.size();) {
            ClientDragon& d = dragons[i];
            KyubuCreature c = 0;
            KyubuCreatureInfo info = {};
            if (m.creature_find(d.id, c) != KY_OK || m.creature_get(c, info) != KY_OK) {
                health_bar.remove(d.bar);
                if (d.seen) gone_at = {d.px, d.py, 1.0};   // `dragon tp to` after a kill: the egg drops there
                // Gone from this side's World is not always dead: the game drops a creature that is out of reach (the leap takes it high up) and makes
                // it again when it is back, and the new one wears nothing until the body is on. Waiting for it here puts the body on in the frame it
                // is back (the server side's announcement comes up to a second later: the vanilla Dragon showed meanwhile), with the full hp it was
                // at (the bar's full is not the hp the new copy shows first).
                bool waiting = false;
                for (const Pending& p : pending)
                    if (p.id == d.id) waiting = true;
                if (!waiting && d.seen) {
                    Pending np{d.id, d.variant};
                    np.full_hp = std::max(d.full_hp, d.hp_most);
                    pending.push_back(np);
                }
                dragons.erase(dragons.begin() + long(i));   // gone (killed, or out of the world)
                continue;
            }
            ++i;
            if (!d.name_logged) {   // the own-name line the server side wrote, once it reaches this client
                const std::string name = name_of(c);
                d.name_wait_s += float(dt);
                if (!name.empty() || d.name_wait_s >= 5.0f) {   // after 5 s, what is there (an empty name: the game's own plate)
                    d.name_logged = true;
                    m.info("draconix: dragon %lld's plate name on this client: %s, hp %.1f (read)", (long long)d.id, name.empty() ? "(none)" : name.c_str(),
                           double(info.hp));
                }
            }
            KyubuBodyState st = {};
            st.size = sizeof st;
            KyubuBodyMarker marks[8] = {};
            uint32_t nmarks = 0;
            if (m.creature_body_read(c, &st, marks, 8, &nmarks) != KY_OK || st.clip < 0 || st.clip >= kClipCount) continue;
            // the speed the game shows, smoothed over about 0.1 s (the server side moves it once a tick, the frames come faster)
            const double cpx = double(info.pos[0]) / 65536.0, cpy = double(info.pos[1]) / 65536.0;
            if (!d.seen) {
                d.seen = true;
                d.px = cpx;
                d.py = cpy;
            }
            const float a = float(1.0 - std::exp(-dt / 0.1));
            d.vx += (float((cpx - d.px) / dt) - d.vx) * a;
            d.vy += (float((cpy - d.py) / dt) - d.vy) * a;
            d.px = cpx;
            d.py = cpy;
            const float speed = std::sqrt(d.vx * d.vx + d.vy * d.vy);
            // the clip the server side tells: its own clips once each at its time, the walk clips by the pick (phase kept within a gait)
            const char* clip = kClips[st.clip];
            float clip_ms = st.time_ms;
            if (d.has_state) {
                const uint32_t before = d.seen_seq;
                const state::Start pl = state::playback(d.st, d.seen_seq, clip, st.time_ms);
                if (pl.play) {
                    const KyubuResult r = m.creature_body_play(c, pl.clip, pl.start_ms, pl.loop ? KY_BODY_LOOP : 0, pl.fade_ms);
                    m.info("draconix: dragon %lld plays %s from %.0f ms (was %s) seq %u target %lld -> %d", (long long)d.id, pl.clip, pl.start_ms, clip,
                           unsigned(d.st.seq), (long long)d.st.target, int(r));
                    if (r == KY_OK) {
                        clip = pl.clip;
                        clip_ms = pl.start_ms;
                    } else {
                        d.seen_seq = before;
                    }
                }
            }
            if (d.has_state) {   // the game's hit shows its damage number on this side: a dragon the server side holds invulnerable must not show one
                const uint32_t want = (d.st.flags & state::kInvulnerable) ? uint32_t(KY_CREATURE_INVULNERABLE) : 0u;
                if ((info.flags & uint32_t(KY_CREATURE_INVULNERABLE)) != want && d.inv_tried != int(want != 0)) {
                    d.inv_tried = int(want != 0);   // once for each change: a loader that refuses it is not asked every frame
                    const KyubuResult fr = m.creature_set_flags(c, (info.flags & ~uint32_t(KY_CREATURE_INVULNERABLE)) | want);
                    m.info("draconix: dragon %lld is %s on this side (no damage number) -> %d", (long long)d.id, want ? "invulnerable" : "vulnerable", int(fr));
                }
            }
            const bool fighting = d.has_state && dragon::music::wanted(brain::State(d.st.state), clip_ms, distance_to_player(info.pos));
            if (fighting) music_want = true;
            // the health bar shows while the fight music would play (awake and near), against the most hp seen
            health_bar.frame(d.bar, fighting, info.hp, std::max(std::max(d.hp_most, d.full_hp), info.hp), dragon::display_name(d.variant));
            // a walk clip plays at the speed seen over the clip's own, so the feet keep pace while the speed eases; a clip of
            // the brain's at the rate the server side tells; the black dragon's walks are faster too (kBlackHaste), its idle is not
            const move::Gait playing = move::gait_of_clip(clip);
            const bool brain_clip = d.has_state && brain::Clip(d.st.clip) != brain::Clip::Move;
            const float haste = d.variant == uint8_t(dragon::Variant::Black) ? dragon::kBlackHaste : 1.0f;
            const float rate = playing != move::Gait::Stand ? move::clip_rate(playing, speed, tuning.scale, move::kRateMax * haste)
                               : brain_clip && d.st.rate > 0.0f   ? d.st.rate
                                                                  : 1.0f;
            m.creature_body_rate(c, rate);
            // the look at the target the server side names
            KyubuCreature tc = 0;
            KyubuCreatureInfo tinfo = {};
            const bool has_target = d.has_state && d.st.target != 0 && m.creature_find(d.st.target, tc) == KY_OK && m.creature_get(tc, tinfo) == KY_OK;
            d.offsets = look_step(d.look, info.pos, info.body_yaw, clip, clip_ms, has_target ? tinfo.pos : nullptr, float(dt));
            m.creature_body_offset(c, 0, 0, d.offsets.root_pos, kLookGroup);
            m.creature_body_offset(c, 2, 0, d.offsets.head_pos, kLookGroup);
            m.creature_body_offset(c, 1, 1, d.offsets.body_rot, kLookGroup);
            m.creature_body_weight(c, kLookGroup, d.look.weight);
            effects_frame(d, info, clip, clip_ms, marks, nmarks, float(dt));
            sounds_frame(d, info, clip, clip_ms, float(dt));
            if (++d.frames % 120 == 1 && playing != move::Gait::Stand)
                m.info("draconix: dragon %lld clip %s at %.0f ms rate %.2f speed %.2f look yaw %.1f pitch %.1f weight %.2f", (long long)d.id, clip,
                       st.time_ms, rate, speed, d.look.yaw.x, d.look.pitch.x, d.look.weight);
        }
    }

    // The effects of a dragon's clip: the flame while its clip switches it on, the landing's at its markers, the landing mark.
    void effects_frame(ClientDragon& d, const KyubuCreatureInfo& info, const char* clip, float clip_ms, const KyubuBodyMarker* marks, uint32_t nmarks,
                       float dt) {
        if (!fx || !poser.has_fx) return;
        dragon::fx::Place at;
        for (int i = 0; i < 3; ++i) at.pos[i] = info.pos[i];
        at.yaw = info.body_yaw;
        const bool flame = std::strcmp(clip, "flame") == 0;
        // the wake-up roar: its rings and beams start with the roar sound (sound.hpp: sleep_up at 2330 ms)
        const bool waking = std::strcmp(clip, "sleep_up") == 0;
        const bool roar_now = waking && clip_ms >= 2330.0f && d.roar_prev_ms >= 0.0f && d.roar_prev_ms < 2330.0f;
        if (!waking) d.roar.on = false;
        d.roar_prev_ms = waking ? clip_ms : -1.0f;
        if (flame || nmarks > 0 || roar_now || d.roar.on || !d.roar.streaks.empty()) {
            const kanimator::Solved s = poser.solve(clip, clip_ms, false, &d.offsets, d.look.weight);
            fx->purple = d.variant == uint8_t(dragon::Variant::Black);
            if (roar_now) fx->roar_start(d.roar, s, at);
            else fx->roar_step(d.roar, s, at, dt);
            if (flame) fx->continuous(s, at, d.carry, dt, attacks::flame_amount(clip_ms, brain_params.flame_on_ms, brain_params.flame_off_ms));
            for (uint32_t k = 0; k < nmarks; ++k) {
                if (marks[k].clip < 0 || marks[k].clip >= kClipCount) continue;
                m.info("draconix: dragon %lld marker %s of %s", (long long)d.id, marks[k].name, kClips[marks[k].clip]);
                fx->marker(marks[k].name, s, at);
            }
        }
        const bool marked = d.has_state && (d.st.flags & state::kMarked) != 0;
        if (marked && !d.mark_shown)
            fx->mark_landing(d.st.land, hits.slam_radius, brain_params.leap_mark_s);
        d.mark_shown = marked;
    }

    // Blocks from `pos` to the local player (a great distance with no player yet).
    // On the ground, not in the air: a leap lifts the dragon out of sight and the fight goes on (music::horizontal_distance).
    float distance_to_player(const int64_t pos[3]) {
        KyubuCreature p = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(p) != KY_OK || m.creature_get(p, info) != KY_OK) return 1.0e9f;
        return dragon::music::horizontal_distance(pos, info.pos);
    }

    // The fight's music: fades in with the wake-up roar, plays at the same volume wherever the local player is while the dragon
    // fights and the player is within music::kRadius of it, fades out when it gives up, dies or the player leaves. The volume
    // follows the game's sound option (the music option's place in the game is not mapped).
    void music_frame(KyubuEvent& e) {
        if (!music_out.ok()) return;
        double dt = 1.0 / 60.0;
        if (e.data && e.data_size >= sizeof(KyubuFrameData)) dragon::walk::gait_dt(static_cast<KyubuFrameData*>(e.data)->dt, dt);
        const bool was = !music_fade.silent();
        music_fade.step(music_want, float(dt));
        int32_t option = 100;
        if (m.game_option_get(KY_OPTION_SOUND_VOLUME, option) != KY_OK) option = 100;
        music_out.set_volume(music_fade.level * dragon::music::kGain * float(option) * 0.01f);
        if (was != !music_fade.silent()) m.info("draconix: boss music %s", was ? "ended" : "started");
    }

    // How loud a dragon at `pos` is to the local player: 1 beside it, 0 from sound::kRange on (and with no player yet).
    float heard(const int64_t pos[3]) {
        KyubuCreature p = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(p) != KY_OK || m.creature_get(p, info) != KY_OK) return 0.0f;
        double d2 = 0;
        for (int i = 0; i < 3; ++i) d2 += double(pos[i] - info.pos[i]) / 65536.0 * (double(pos[i] - info.pos[i]) / 65536.0);
        return dragon::sound::fade(float(std::sqrt(d2)));
    }

    // How much of a dragon's sound at `pos` the local player hears through the den (its sounds stay in its room):
    // 1 for a dragon in no den's room (den_layout is the den nearest the player, den_lights_frame), else den.hpp room_hearing of the player.
    float den_heard(const int64_t pos[3]) {
        if (!den_layout) return 1.0f;
        double u, v, z;
        dragon::den::local_f(*den_layout, double(pos[0]) / 65536.0, double(pos[1]) / 65536.0, double(pos[2]) / 65536.0, u, v, z);
        if (dragon::den::room_hearing(*den_layout, u, v, double(den_layout->floor)) <= 0.0f) return 1.0f;   // the dragon is not over this den's room
                                                                                                     // (x and y only: a leap lifts it past the roof)
        KyubuCreature p = 0;
        KyubuCreatureInfo info = {};
        if (m.creature_player(p) != KY_OK || m.creature_get(p, info) != KY_OK) return 0.0f;
        dragon::den::local_f(*den_layout, double(info.pos[0]) / 65536.0, double(info.pos[1]) / 65536.0, double(info.pos[2]) / 65536.0, u, v, z);
        return dragon::den::room_hearing(*den_layout, u, v, z);
    }

    void play_sound(int64_t id, const KyubuCreatureInfo& info, const char* file, float volume, float pitch, const char* why) {
        const float v = volume * heard(info.pos);
        const int r = v > 0.0f ? int(sound_out(file, v, pitch)) : -1;
        m.info("draconix: sound %s of dragon %lld (%s) volume %.2f pitch %.2f -> %s", file, (long long)id, why, v, pitch,
               r == KY_OK ? "played" : r < 0 && v <= 0.0f ? "too far" : r == KY_E_NOT_FOUND ? "NOT LOADED" : "no engine");
    }

    // The sounds of a dragon's clip: each cue as the clip's time passes it, and a groan when a hit takes a good share
    // of its hp (the game's own groans are for critical hits, which this side cannot tell from the hp).
    void sounds_frame(ClientDragon& d, const KyubuCreatureInfo& info, const char* clip, float clip_ms, float dt) {
        // a clip that has just started plays its cues from its start (a clip joined late, such as a sleeper's, from where it is)
        const bool same = d.snd_clip == clip && clip_ms >= d.snd_ms;
        const float prev = same ? d.snd_ms : (clip_ms < 250.0f ? -1.0f : clip_ms);
        const float room = den_heard(info.pos);
        dragon::sound::passed(clip, prev, clip_ms, [&](const dragon::sound::Cue& c) { play_sound(d.id, info, c.file, c.volume * room, c.pitch, clip); });
        // the chomp: on each bite the server side counts as landed on a player (a dodged or missed bite makes none)
        if (d.has_state) {
            if (!d.bites_known) {
                d.bites_heard = d.st.bites;
                d.bites_known = true;
            } else if (d.st.bites != d.bites_heard) {
                d.bites_heard = d.st.bites;
                play_sound(d.id, info, dragon::sound::kBiteLanded, room, 1.0f, "bite landed");
            }
        }
        d.snd_clip = clip;
        d.snd_ms = clip_ms;
        d.groan_wait -= dt;
        if (info.hp > d.hp_most) d.hp_most = info.hp;
        if (d.full_hp > d.hp_most) d.hp_most = d.full_hp;
        if (d.hp > 0.0f && info.hp > 0.0f && d.hp - info.hp >= dragon::sound::kHurtShare * d.hp_most && d.groan_wait <= 0.0f) {
            d.groan_wait = dragon::sound::kHurtEveryS;
            play_sound(d.id, info, dragon::sound::kHurt, room, 1.0f + 0.1f * float(d.frames % 11) / 10.0f, "hurt");
        }
        d.hp = info.hp;
    }

    // ---- server
    // Makes a sleeping dragon at req's place and queues it for tick, which then tells `connection` its id once the creature is in the
    // map. -1 tells nobody at once. Every client then hears of it each kAnnounceS and gets its state, whoever asked for it.
    // False when the game refused the spawn.
    bool spawn_dragon(const dragon::SpawnRequest& req, int64_t connection) {
        if (!posed) {   // no rig, no hit volumes: the brain would run a dragon that hurts nobody (load_pose logged the cause)
            m.error("draconix: no dragon made: the body was not loaded (%s)", poser.error.c_str());
            return false;
        }
        Walker w;
        w.params = brain_params;   // before den_room_of, which adds the room's limits
        int32_t den_zone[2] = {-1, -1};
        den_room_of(req, w, den_zone);   // the den first: a den's dragon is the target of its site's dungeon quest
        KyubuSpawn s = {};
        s.entity_type = dragon::kEntityTypeDragon;
        s.hostile_type = 1;
        s.behavior = KY_SPAWN_STILL;
        s.level = req.level < 1 ? 1 : req.level;
        for (int i = 0; i < 3; ++i) s.pos[i] = req.pos[i];
        s.body_yaw = req.yaw;
        // Killing it completes the quest of the den's area (the vanilla dungeon's quest, which the den's site keeps), as a vanilla
        // dungeon's guards do. A loader without the quest fields (1.4) or without the spawn_quest primitive refuses: spawn it without.
        const bool quest = w.room && m.api()->version >= ((1u << 16) | 5u);
        if (quest) {
            s.quest = KY_SPAWN_QUEST_DUNGEON;
            s.quest_zone[0] = den_zone[0];
            s.quest_zone[1] = den_zone[1];
        }
        KyubuCreature c = 0;
        KyubuResult r = m.creature_spawn(s, c);
        if (quest && r != KY_OK) {
            m.info("draconix: the dragon is not the den's quest target (creature_spawn %d); spawned without it", int(r));
            s.quest = KY_SPAWN_QUEST_NONE;
            r = m.creature_spawn(s, c);
        }
        if (r == KY_OK) r = m.creature_set_flags(c, KY_CREATURE_UNSTOPPABLE | KY_CREATURE_INVULNERABLE);
        m.info("draconix: spawn %s level %d (wake %d) at %.1f %.1f %.1f -> %d", req.variant ? "black" : "red", s.level,
               req.variant ? (req.wake_players ? int(req.wake_players) : tuning.black_wake_players) : brain_params.wake_players,
               s.pos[0] / 65536.0, s.pos[1] / 65536.0, s.pos[2] / 65536.0, int(r));
        if (r != KY_OK) return false;   // the creature enters the map after this step: tick() tells the id then
        if (s.quest == KY_SPAWN_QUEST_DUNGEON) m.info("draconix: the dragon is the quest target of the den in zone %d %d", den_zone[0], den_zone[1]);
        w.h = c;
        w.reply_to = connection;
        w.variant = req.variant;
        w.flags = KY_CREATURE_UNSTOPPABLE | KY_CREATURE_INVULNERABLE;
        if (req.variant == uint8_t(dragon::Variant::Black)) {   // the name is written once it is placed
            w.params.wake_players = req.wake_players ? int(req.wake_players) : tuning.black_wake_players;
            w.params.attack_speed = dragon::kBlackAttackSpeed;
            w.params.windup_mul = dragon::kBlackWindupHaste / dragon::kBlackHaste;
            w.params.takeoff_mul = 1.0f / dragon::kBlackHaste;
            w.params.haste = dragon::kBlackHaste;
            w.params.leap_hang_s /= dragon::kBlackHaste;
            w.damage_mul = dragon::kBlackDamageMultiplier;
            w.hp_mul = dragon::kBlackHpMultiplier;
        }
        w.brain.rng ^= uint32_t(walkers.size() + 1) * 0x9E3779B9u;
        walkers.push_back(w);
        return true;
    }

    // A dragon spawned in a den's room (a den's own, or `den dragon`) fights in that room alone: the den is
    // looked for round the spawn spot, and the first whose room holds the spot gives its ellipse (den.hpp room_bounds).
    // `zone`: the den's dungeon zone (its anchor is the zone's centre column), left as it is when no den's room holds the spot.
    void den_room_of(const dragon::SpawnRequest& req, Walker& w, int32_t zone[2]) {
        const KyubuApi* api = m.api();
        if (api->size < offsetof(KyubuApi, structure_find) + sizeof(void*)) return;
        const double sx = double(req.pos[0]) / 65536.0, sy = double(req.pos[1]) / 65536.0;
        KyubuStructureInstance found[4] = {};
        for (auto& f : found) f.size = sizeof f;
        uint32_t count = 0;
        const KyubuResult r = api->structure_find(m.handle(), kDenId, int32_t(std::floor(sx)), int32_t(std::floor(sy)), dragon::den::kReach + 64, found, 4,
                                                  &count);
        for (uint32_t i = 0; r == KY_OK && i < std::min<uint32_t>(count, 4); ++i) {
            const dragon::den::Plan p = dragon::den::make_layout(found[i].anchor[0], found[i].anchor[1], found[i].anchor[2]);
            double cx, cy;
            float ax, ay;
            dragon::den::room_bounds(p, cx, cy, ax, ay);
            const double u = (sx - cx) / ax, v = (sy - cy) / ay;
            if (ax <= 0.0f || ay <= 0.0f || u * u + v * v > 1.0) continue;
            w.room = true;
            w.room_wx = cx, w.room_wy = cy;
            dragon::den::room_band(p, w.room_z0, w.room_z1);
            w.params.room = true;
            w.params.room_ax = ax, w.params.room_ay = ay;
            zone[0] = int32_t(std::floor(double(found[i].anchor[0]) / 256.0));
            zone[1] = int32_t(std::floor(double(found[i].anchor[1]) / 256.0));
            m.info("draconix: the dragon at %.0f %.0f fights in the room of the den at %d %d %d: centre %.0f %.0f, half axes %.0f x %.0f blocks", sx, sy,
                   found[i].anchor[0], found[i].anchor[1], found[i].anchor[2], cx, cy, double(ax), double(ay));
            m.info("draconix: its room's height: %.0f to %.0f", w.room_z0, w.room_z1);
            return;
        }
        m.info("draconix: the dragon at %.0f %.0f is in no den's room (%d, %u den(s) near): leash %.0f blocks", sx, sy, int(r), unsigned(count),
               double(w.params.leash));
    }

    static void KYUBU_CALL on_spawn_request(uint32_t connection, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        dragon::SpawnRequest req = {};
        dragon::SpawnReply rep = {};
        if (!self->dev_commands()) self->m.warn("draconix: spawn request from connection %u ignored: dev_commands is off", unsigned(connection));
        else if (len >= sizeof req) {
            std::memcpy(&req, data, sizeof req);
            rep.variant = req.variant;
            if (self->spawn_dragon(req, int64_t(connection))) return;
        }
        self->m.send(kSpawnedChannel, connection, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof rep));
    }

    static void KYUBU_CALL on_walk_request(uint32_t connection, const uint8_t* data, uint32_t len, void* user) {
        auto* self = static_cast<Draconix*>(user);
        if (!self->dev_commands()) {
            self->m.warn("draconix: test order from connection %u ignored: dev_commands is off", unsigned(connection));
            return;
        }
        dragon::WalkRequest w = {};
        if (len < sizeof w) return;
        std::memcpy(&w, data, sizeof w);
        if (w.what == dragon::WalkRequest::Brain) {
            self->manual = w.reserved[0] == 0;
            self->drive = Drive::None;
            self->m.info("draconix: brain %s", self->manual ? "off" : "on");
            return;
        }
        if (w.what == dragon::WalkRequest::Only) {
            const brain::Attack only = brain::Attack(w.reserved[0] & 3);
            self->brain_params.only = only;
            for (Walker& k : self->walkers) k.params.only = only;
            self->m.info("draconix: attacks: only %d (0: all)", int(only));
            return;
        }
        if (w.what == dragon::WalkRequest::Hurt) {   // for testing: a hit of the first player's on every awake dragon, at the next tick
            self->hurt_share = w.back > 0.0f && w.back <= 10.0f ? w.back : 0.1f;   // above 1: the game's defence leaves a few hp of a hit of the full hp
            self->m.info("draconix: hurt: %.0f %% of each awake dragon's full hp", double(self->hurt_share) * 100.0);
            return;
        }
        if (w.what == dragon::WalkRequest::EggChance) {
            self->tuning.egg_chance = w.back >= 0.0f && w.back <= 1.0f ? w.back : dragon::Tuning().egg_chance;
            self->m.info("draconix: egg chance %.2f", double(self->tuning.egg_chance));
            return;
        }
        self->manual = true;   // an order by hand: the brain is off until `dragon brain on`
        self->goal[0] = w.goal[0];
        self->goal[1] = w.goal[1];
        self->back_left = w.what == dragon::WalkRequest::Back && w.back > 0.0f && w.back <= 100.0f ? w.back : 0.0f;
        self->drive = w.what == dragon::WalkRequest::Walk || w.what == dragon::WalkRequest::Gallop ? Drive::Goto
                      : self->back_left > 0.0f ? Drive::Back : Drive::None;
        self->drive_gait = w.what == dragon::WalkRequest::Gallop ? move::Gait::Gallop : move::Gait::Walk;
        self->m.info("draconix: order %d: goal %.1f %.1f, back %.1f blocks", int(w.what), w.goal[0], w.goal[1], self->back_left);
    }

    // The ground under (x, y) in blocks: the top of the first solid block going down from zfrom (`depth` blocks at most), and the water
    // over it. Leaves are not ground for the boss (block type 8): it walks under and through tree tops, not on them.
    // `leaves`: they are for the pet, which is small enough to stand on a tree with its owner.
    static constexpr int32_t kAboveAnyColumn = 1 << 20;   // a height no terrain reaches
    dragon::Ground ground_at(double x, double y, float zfrom, int depth = 40, bool leaves = false) const {
        dragon::Ground g;
        const int64_t bx = int64_t(std::floor(x)), by = int64_t(std::floor(y));
        const int64_t zs = floor_block(int64_t(double(zfrom) * 65536.0));
        float water_top = -1e9f;
        for (int i = 0; i < depth; ++i) {
            const int64_t zb = zs - i;
            const int kind = block_kind(bx, by, zb);
            if (kind < 0) return g;   // the column is not loaded
            if (kind == 2 && water_top < -1e8f) water_top = float(zb + 1);
            if (kind != 0 && kind != 2 && (leaves || kind != 8)) {
                if (block_kind(bx, by, kAboveAnyColumn) != 0) return g;   // a loaded column has air above its top
                g.ok = true;
                g.top = float(zb + 1);
                g.water = water_top > -1e8f && water_top > g.top ? water_top - g.top : 0.0f;
                return g;
            }
        }
        return g;
    }

    // The ground a leap lands on. The scan starts at the target's feet, so a target in a cave lands on the cave floor, not on the
    // hilltop above it, and an airborne target on the ground below it. No target: 40 blocks over the dragon.
    dragon::Ground leap_ground(double x, double y, const std::vector<PlayerInfo>& players, int64_t target, float dragon_z) const {
        for (const PlayerInfo& p : players)
            if (p.id == target) return ground_at(x, y, float(double(p.pos[2]) / 65536.0), 120);
        for (const PlayerInfo& p : pets)
            if (p.id == target) return ground_at(x, y, float(double(p.pos[2]) / 65536.0), 120);
        return ground_at(x, y, dragon_z + 40.0f, 120);
    }

    // The players of the World: their ids from creature_list once a second (hostile type 0), their places and hp every tick.
    void read_players(double dt) {
        players_wait -= dt;
        if (players_wait <= 0.0) {
            players_wait = 1.0;
            player_ids.clear();
            // a pet is the creature a player's pet_id names; a wild tameable animal is type 5 too, but nobody names it
            pet_ids.clear();
            pet_owner.clear();
            for (const KyubuCreature c : creatures(1u << 0)) {
                KyubuCreatureInfo info = {};
                if (player_ids.size() >= 64 || m.creature_get(c, info) != KY_OK) continue;
                const int64_t id = info.id, pet = info.pet_id;
                player_ids.push_back(id);
                if (pet != 0 && pet != id && pet_ids.size() < 64 && std::find(pet_ids.begin(), pet_ids.end(), pet) == pet_ids.end())
                    pet_ids.push_back(pet);
                if (pet != 0 && pet != id && pet_owner.size() < 64) pet_owner.push_back({id, pet});   // a runtime id is negative
            }
        }
        pets.clear();
        for (int64_t id : pet_ids) {
            PlayerInfo p;
            KyubuCreatureInfo info = {};
            if (m.creature_find(id, p.h) != KY_OK || m.creature_get(p.h, info) != KY_OK || info.hostile_type != 5 || !(info.hp > 0.0f)) continue;
            p.id = id;
            p.pet = true;
            for (int i = 0; i < 3; ++i) p.pos[i] = info.pos[i];
            p.hp = info.hp;
            pets.push_back(p);
        }
        if (pets.size() != pets_logged) {
            pets_logged = pets.size();
            m.info("draconix: %zu pet(s) the dragons can target", pets_logged);
        }
        players.clear();
        players_refused = 0;
        for (int64_t id : player_ids) {
            PlayerInfo p;
            KyubuCreatureInfo info = {};
            if (m.creature_find(id, p.h) != KY_OK || m.creature_get(p.h, info) != KY_OK || info.hostile_type != 0 || !(info.hp > 0.0f)) {
                ++players_refused;
                continue;
            }
            p.id = id;
            for (int i = 0; i < 3; ++i) p.pos[i] = info.pos[i];
            p.hp = info.hp;
            players.push_back(p);
        }
    }

    // What a dragon's threat map holds for the creature `who`, 0 for none.
    static float threat_of(const std::vector<dragon::egg::ThreatEntry>& held, int64_t who) {
        for (const dragon::egg::ThreatEntry& t : held)
            if (t.who == who) return std::isfinite(t.threat) ? t.threat : 0.0f;
        return 0.0f;
    }

    // A player in the first `window` ms of a dodge roll (tuning.hpp: kRollDodgeMs, the black dragon's is shorter): the bite and the slam pass through it (the game's own hit path does not
    // look at the roll).
    bool rolling(const PlayerInfo& p, uint8_t variant) const {
        KyubuCreatureState st = {};
        const uint32_t roll = state_of(p.h, st) && st.roll_ms > 0 ? uint32_t(st.roll_ms) : 0u;
        const uint32_t window = variant == uint8_t(dragon::Variant::Black) ? dragon::kBlackRollDodgeMs : dragon::kRollDodgeMs;
        return roll <= kRollMs && roll + window >= kRollMs && roll > 0;
    }

    void queue_hit(const Walker& w, const PlayerInfo& p, float share, int stun_ms, const float knock[3], uint32_t flags, const char* what,
                   uint32_t bite = 0) {
        PendingHit h;
        h.attacker = w.h;
        h.target = p.id;
        h.hit.size = sizeof h.hit;
        h.hit.damage = share * w.damage_stat * w.damage_mul * tuning.damage;
        h.hit.stun_ms = stun_ms;
        for (int i = 0; i < 3; ++i) h.hit.knock[i] = knock[i];
        h.hit.flags = flags;
        h.what = what;
        h.n = w.attack_n[int(w.logged_attack) & 3];
        h.bite = bite;
        if (pending_hits.size() < 256) pending_hits.push_back(h);
    }

    // The moments of an attack this tick: the volume on the posed body, the players in it, a hit each for the next World step.
    void attack_moments(Walker& w, const KyubuCreatureInfo& info, const brain::Out& o, const look::Offsets& offs) {
        if (!posed || !(o.bite_hit || o.flame_tick || o.slam)) return;
        const float yaw = w.walk.st.yaw;
        const kanimator::Solved s = poser.solve(brain::clip_name(o.clip), o.clip_ms, false, &offs, w.look.weight);
        // a player's place, blocks from the dragon's creature
        auto rel = [&](const PlayerInfo& p, float out[3]) {
            for (int i = 0; i < 3; ++i) out[i] = float(double(p.pos[i] - info.pos[i]) / 65536.0);
        };
        const float r = yaw * 0.017453292519943295f, fwd[3] = {-std::sin(r), std::cos(r), 0.0f};
        int in = 0;
        std::vector<const PlayerInfo*> victims;   // the players, then their pets: the game's hit path takes a pet as a target like a player
        for (const PlayerInfo& p : players) victims.push_back(&p);
        for (const PlayerInfo& p : pets) victims.push_back(&p);
        if (o.bite_hit) {
            float jaw[3];
            if (!poser.piece_centre(s, "jaw_m", yaw, jaw)) return;
            const float knock[3] = {fwd[0] * hits.bite_knock, fwd[1] * hits.bite_knock, 3.0f};
            for (const PlayerInfo* vp : victims) {
                const PlayerInfo& p = *vp;
                float at[3];
                rel(p, at);
                if (!attacks::in_sphere(jaw, hits.bite_radius + hits.target_radius, at)) continue;
                if (rolling(p, w.variant)) {
                    m.info("draconix: bite of %lld: player %lld rolled through it (bite %u)", (long long)info.id, (long long)p.id, w.attack_n[1]);
                    continue;
                }
                queue_hit(w, p, hits.bite_damage, hits.bite_stun_ms, knock, 0, "bite", w.attack_n[1]);
                ++in;
            }
            m.info("draconix: bite of %lld at %.0f ms: jaw %.1f %.1f %.1f from it (%.0f degrees off its line), %d player(s) in reach (bite %u)",
                   (long long)info.id, o.clip_ms, jaw[0], jaw[1], jaw[2],
                   double(dragon::wrap180(dragon::yaw_to(jaw[0], jaw[1]) - yaw)), in, w.attack_n[1]);
        }
        if (o.flame_tick && poser.has_fx) {
            const int e = poser.emitter("flame_core");
            if (e < 0) return;
            const kanimator::Affine f = poser.frame(s, poser.fx.emitters[size_t(e)].parent, poser.fx.emitters[size_t(e)].steps);
            const float along[3] = {f.r[0][1], f.r[1][1], f.r[2][1]}, none[3] = {0, 0, 0};
            float apex[3], way[3];
            poser.point(f.t, yaw, apex);
            dragon::pose::Poser::dir(along, yaw, way);
            for (const PlayerInfo* vp : victims) {
                const PlayerInfo& p = *vp;
                float at[3];
                rel(p, at);
                // the fire meets the player's hitbox, not only its centre (so a player under the neck takes the fire), as the pet's fire does
                float tbox[3] = {2.0f * hits.target_radius, 2.0f * hits.target_radius, 2.0f * hits.target_radius};
                {
                    KyubuCreatureState tst = {};
                    tst.size = sizeof tst;
                    if (p.h && m.creature_state_get(p.h, &tst) == KY_OK && tst.box[0] > 0.0f && tst.box[1] > 0.0f && tst.box[2] > 0.0f)
                        for (int i = 0; i < 3; ++i) tbox[i] = tst.box[i];
                }
                if (!attacks::in_flame_box(hits, apex, way, at, tbox)) continue;
                queue_hit(w, p, hits.flame_damage, 0, none, KY_HIT_MAGIC, "flame");
                ++in;
            }
            if (in > 0 || ++log_tick % 4 == 0)
                m.info("draconix: flame of %lld at %.0f ms: from %.1f %.1f %.1f toward %.2f %.2f %.2f, %d player(s) in the cone (flame %u)",
                       (long long)info.id, o.clip_ms, apex[0], apex[1], apex[2], way[0], way[1], way[2], in, w.attack_n[2]);
        }
        if (o.slam) {
            float centre[3] = {0, 0, float(-kStandLift)};
            for (const kanimator::Shockwave& sw : poser.fx.shockwaves)
                if (sw.name == "ring_slam") poser.point(poser.frame(s, sw.parent, sw.steps).t, yaw, centre);
            for (const PlayerInfo* vp : victims) {
                const PlayerInfo& p = *vp;
                float at[3], knock[3];
                rel(p, at);
                if (!attacks::in_disc(centre, hits.slam_radius + hits.target_radius, hits.slam_height, at)) continue;
                if (rolling(p, w.variant)) {
                    m.info("draconix: slam of %lld: player %lld rolled through it (leap %u)", (long long)info.id, (long long)p.id, w.attack_n[3]);
                    continue;
                }
                attacks::slam_push(centre, at, hits.slam_knock, knock);
                queue_hit(w, p, hits.slam_damage, hits.slam_stun_ms, knock, 0, "slam");
                ++in;
            }
            if (w.variant == uint8_t(dragon::Variant::Black)) {   // the slam leaves a circle on the ground where it struck
                dragon::slam_circle::Spot spot;
                for (int i = 0; i < 2; ++i) spot.pos[i] = info.pos[i] + int64_t(double(centre[i]) * 65536.0);
                spot.pos[2] = int64_t(w.land_z * 65536.0);
                w.circles.add(spot);
                m.info("draconix: slam circle of %lld at %.1f %.1f %.1f (%u now, leap %u)", (long long)info.id, double(spot.pos[0]) / 65536.0,
                       double(spot.pos[1]) / 65536.0, double(spot.pos[2]) / 65536.0, unsigned(w.circles.spots.size()), w.attack_n[3]);
            }
            m.info("draconix: slam of %lld: %d player(s) within %.1f blocks (leap %u)", (long long)info.id, in, hits.slam_radius, w.attack_n[3]);
        }
    }

    // The black dragon's slam circles, every tick (slam_circle.hpp): they go when it gives up the fight or dies, and burn who stands
    // in one, its pets too.
    void circles_step(Walker& w, bool over, float dt) {
        if (over && !w.circles.spots.empty()) {
            m.info("draconix: %u slam circle(s) of %lld go out", unsigned(w.circles.spots.size()), (long long)w.game_id);
            w.circles.clear();
        }
        if (w.circles.burn_due(dt)) {
            const float none[3] = {0, 0, 0};
            for (const std::vector<PlayerInfo>* list : {&players, &pets})
                for (const PlayerInfo& p : *list)
                    if (w.circles.holds(p.pos, hits.target_radius))
                        queue_hit(w, p, dragon::slam_circle::kDamage, 0, none, KY_HIT_MAGIC, "circle");
        }
        tell_circles(w, dt);
    }

    // The list to every client: on a change, and again every kResendS while it has circles.
    void tell_circles(Walker& w, float dt) {
        w.circles.resend_left -= dt;
        if (!(w.circles.dirty || (!w.circles.spots.empty() && w.circles.resend_left <= 0.0f))) return;
        const std::vector<uint8_t> msg = dragon::slam_circle::pack(w.game_id, w.circles);
        m.send(dragon::slam_circle::kChannel, KY_CONN_ALL_CLIENTS, std::span<const uint8_t>(msg.data(), msg.size()));
        w.circles.dirty = false;
        w.circles.resend_left = dragon::slam_circle::kResendS;
    }

    // The hits queued by the ticks, inside the World step: the game's own hit path (armour, dodge, block, the number, the kill).
    void world_step() {
        egg_drop_step();
        for (const PendingHit& h : pending_hits) {
            KyubuCreature t = 0;
            KyubuCreatureInfo before = {}, after = {};
            if (m.creature_find(h.target, t) != KY_OK || m.creature_get(t, before) != KY_OK) continue;
            // The game stuns a target only once its stun timer is below -3000 (3 s after the last stun); the loader writes the stun it is
            // given without that test, so a bite or slam on a stunned or just-recovered target must ask for none (then applyHit also
            // takes the push down to a tenth, as for any hit on a stunned creature).
            KyubuHit hit = h.hit;
            // A dragon companion cannot be stunned, but the stun timer the loader writes still draws the stun indicator over
            // it: a hit on one asks for no stun. Other pets stay stunnable.
            for (const PetWalker& pw : pet_walkers)
                if (pw.id == h.target) { hit.stun_ms = 0; break; }
            KyubuCreatureState st = {};
            st.size = sizeof st;
            int timer = 0;
            if (hit.stun_ms > 0 && m.api()->creature_state_get(m.handle(), t, &st) == KY_OK) {
                timer = st.stun_ms;
                hit.stun_ms = attacks::gated_stun(hit.stun_ms, timer);
                if (hit.stun_ms != h.hit.stun_ms)
                    m.info("draconix: %s on %lld: no stun, its stun timer is %d (the game stuns below -%d)", h.what, (long long)h.target, timer,
                           attacks::kStunRecoveryMs);
            }
            int landed = 0;
            const KyubuResult r = m.creature_hit(h.attacker, t, &hit, &landed);
            m.creature_get(t, after);
            m.info("draconix: hit %s on %lld damage %.1f -> %d landed %d hp %.1f -> %.1f (%s hit %u)", h.what, (long long)h.target, h.hit.damage, int(r),
                   landed, before.hp, after.hp, h.what, h.n);
            if (landed && dedicated && before.hostile_type == 0 && (hit.knock[0] != 0.0f || hit.knock[1] != 0.0f || hit.knock[2] != 0.0f)) {
                StruckMsg s;
                s.stun_ms = hit.stun_ms;
                s.target = h.target;
                for (int i = 0; i < 3; ++i) s.knock[i] = hit.knock[i];
                std::strncpy(s.what, h.what, sizeof s.what - 1);
                const KyubuResult sr = m.send(kStruckChannel, KY_CONN_ALL_CLIENTS, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&s), sizeof s));
                m.info("draconix: told the clients %s on %lld: knock %.1f %.1f %.1f, stun %d -> %d", h.what, (long long)h.target, double(s.knock[0]),
                       double(s.knock[1]), double(s.knock[2]), s.stun_ms, int(sr));
            }
            // a bite counts once when it lands on anyone: the clients play the chomp for each new count (state.hpp)
            if (landed && h.bite)
                for (Walker& w : walkers)
                    if (w.h == h.attacker) {
                        if (w.bite_counted != h.bite) {
                            w.bite_counted = h.bite;
                            ++w.bites;
                        }
                        break;
                    }
            if (landed && h.bite)
                for (PetWalker& pw : pet_walkers)
                    if (pw.hnd == h.attacker && pw.bite_counted != h.bite) {
                        pw.bite_counted = h.bite;
                        ++pw.bites;
                    }
        }
        pending_hits.clear();
    }

    // ---- server, every tick (single-player: after each game update)
    void tick(KyubuEvent& e) {
        if (!tick_seen) { tick_seen = true; m.info("draconix: first sim.tick, %zu dragon(s)", walkers.size()); }
        double dt = 0.02;
        if (e.data && e.data_size >= sizeof(KyubuFrameData)) dt = dragon::walk::tick_dt(static_cast<KyubuFrameData*>(e.data)->dt);   // the loader gives milliseconds
        if (!walkers.empty() || !den_dragons.empty() || !natural_anchors_empty() || !egg_walkers.empty() || !hatches.empty() || !pet_walkers.empty()) read_players(dt);
        egg_tick(dt);
        pet_tick(dt);
        spawn_natural(dt);
        const float hurt = hurt_share;   // stays until a dragon is hit: `dragon hurt` before the dragon is engaged waits for it
        bool hurt_landed = false;
        for (size_t i = 0; i < walkers.size();) {
            Walker& w = walkers[i];
            KyubuCreatureInfo info = {};
            const KyubuResult gr = m.creature_get(w.h, info);
            if (gr == KY_E_GONE) {
                m.info("draconix: dragon gone (killed, or its zone left)");
                w.circles.clear();
                tell_circles(w, 0.0f);
                egg_on_gone(w);
                natural_gone(w);
                walkers.erase(walkers.begin() + long(i));
                continue;
            }
            if (gr == KY_OK) {
                w.last_hp = info.hp;
                w.game_id = info.id;
                for (int k = 0; k < 3; ++k) w.last_pos[k] = info.pos[k];
            }
            if (!w.walk.placed && (++wait_log % 100 == 1)) m.info("draconix: waiting for dragon: creature_get %d id %lld", int(gr), (long long)info.id);
            KyubuCreature in_map = 0;   // runtime ids are negative (the game's rule: lowest id, minus 1), so the map says whether it is in
            if (gr != KY_OK || m.creature_find(info.id, in_map) != KY_OK) {   // not in the map yet
                ++i;
                continue;
            }
            auto ground = [this](double x, double y, float zfrom, int depth) { return ground_at(x, y, zfrom, depth); };
            if (!w.walk.placed && w.place_wait < 10.0) {
                // a zone that is still loading answers with no ground, or with one far off the spawn's height: wait for the real one
                const float cz = float(double(info.pos[2]) / 65536.0);
                const dragon::Ground g = ground_at(double(info.pos[0]) / 65536.0, double(info.pos[1]) / 65536.0, cz + 30.0f, 70);
                if (!g.ok || std::fabs(cz - g.top) > 12.0f) {
                    w.place_wait += dt;
                    ++i;
                    continue;
                }
            }
            if (!w.walk.placed) {
                w.walk.place(info.pos, info.body_yaw, true, ground);
                w.spawn_hp = info.hp;
                char ascent_version[32] = {};
                const bool ascent = m.api()->is_mod_loaded("ascent", ascent_version, sizeof ascent_version) == KY_OK;
                w.damage_stat = dragon::damage::stat(info.level, ascent);
                m.info("draconix: dragon %lld level %d: damage stat %.0f", (long long)info.id, int(info.level), double(w.damage_stat));
                // more hp: the game's full hp follows max_hp_multiplier, so the hp written above it is kept
                const float mul = info.hp_multiplier;
                {   // the hit and push box: the game's Dragon size is a lot smaller than this body
                    const KyubuResult r = m.creature_box_set(w.h, dragon::walk::kBoxSize);
                    m.info("draconix: dragon %lld box %.1f x %.1f x %.1f -> %d", (long long)info.id, double(dragon::walk::kBoxSize[0]),
                           double(dragon::walk::kBoxSize[1]), double(dragon::walk::kBoxSize[2]), int(r));
                }
                if (w.variant == uint8_t(dragon::Variant::Black)) {   // the name plate's own-name line: "Black Dragon"
                    const KyubuResult r = m.creature_name_set(w.h, dragon::display_name(w.variant));
                    m.info("draconix: dragon %lld named %s -> %d", (long long)info.id, dragon::display_name(w.variant), int(r));
                }
                if (mul > 0.0f && mul < 1e6f && w.hp_mul != 1.0f && m.creature_hp_multiplier_set(w.h, mul * w.hp_mul) == KY_OK) {
                    const float hp2 = info.hp * w.hp_mul;
                    set_hp(w.h, hp2);
                    w.spawn_hp = hp2;
                    m.info("draconix: dragon %lld hp %.1f -> %.1f (x%.0f, hp multiplier %.1f -> %.1f)", (long long)info.id, info.hp, hp2,
                           double(w.hp_mul), double(mul), double(mul * w.hp_mul));
                    info.hp = hp2;   // this tick's copy
                } else if (w.hp_mul != 1.0f) {
                    m.warn("draconix: dragon %lld hp not raised: multiplier %.2f, hp %.1f", (long long)info.id, double(mul), double(info.hp));
                }
                if (w.reply_to >= 0) {
                    dragon::SpawnReply rep = {};
                    rep.id = info.id;
                    rep.variant = w.variant;
                    rep.ok = 1;
                    rep.full_hp = w.spawn_hp;
                    m.send(kSpawnedChannel, uint32_t(w.reply_to), std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof rep));
                    m.info("draconix: dragon %lld in the map, lift %.2f, hp %.1f", (long long)info.id, w.walk.lift, w.spawn_hp);
                    w.reply_to = -1;
                }
            }
            if (w.walk.placed && (w.announce -= dt) <= 0.0) {   // every client hears of it, one that joined later too
                w.announce = kAnnounceS;
                dragon::SpawnReply rep = {};
                rep.id = info.id;
                rep.variant = w.variant;
                rep.ok = 1;
                rep.full_hp = w.spawn_hp;
                m.send(kSpawnedChannel, KY_CONN_ALL_CLIENTS, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&rep), sizeof rep));
            }
            if (w.walk.placed && hurt > 0.0f && !players.empty() && w.brain.state == brain::State::Engaged && pending_hits.size() < 256) {
                PendingHit h;
                h.attacker = players[0].h;
                h.target = info.id;
                h.hit.size = sizeof h.hit;
                h.hit.damage = hurt * w.spawn_hp;
                h.what = "test hurt";
                pending_hits.push_back(h);
                hurt_landed = true;
            }
            if (w.walk.placed) step_dragon(w, info, float(dt));
            ++i;
        }
        if (hurt_landed) hurt_share = 0.0f;
    }

    // One dragon's tick: the brain, the steering, the attacks' moments, the creature's place and flags, the state for the clients.
    void step_dragon(Walker& w, const KyubuCreatureInfo& info, float dt) {
        dragon::SteerState& ss = w.walk.st;
        // the brain (off while commands give the orders)
        std::vector<brain::Player> seen;
        const std::vector<dragon::egg::ThreatEntry> held = read_threat(w.h);
        // a den's dragon sees nobody over its room's roof or under its floor (the brain judges the room by x and y)
        const auto out_of_band = [&w](const PlayerInfo& p) {
            const double z = double(p.pos[2]) / 65536.0;
            return w.room && (z < w.room_z0 || z > w.room_z1);
        };
        for (const PlayerInfo& p : players) {
            if (out_of_band(p)) continue;
            brain::Player bp;
            bp.id = p.id;
            bp.x = float(double(p.pos[0]) / 65536.0 - w.walk.ox);
            bp.y = float(double(p.pos[1]) / 65536.0 - w.walk.oy);
            bp.threat = threat_of(held, p.id);
            seen.push_back(bp);
        }
        for (const PlayerInfo& p : pets) {
            if (out_of_band(p)) continue;
            brain::Player bp;
            bp.id = p.id;
            bp.pet = true;
            bp.x = float(double(p.pos[0]) / 65536.0 - w.walk.ox);
            bp.y = float(double(p.pos[1]) / 65536.0 - w.walk.oy);
            bp.threat = threat_of(held, p.id);
            seen.push_back(bp);
        }
        brain::Out o;
        if (manual) {
            o.clip = brain::Clip::Move;
            o.state = brain::State::Engaged;
            o.seq = w.brain.seq = w.brain.clip == brain::Clip::Move ? w.brain.seq : w.brain.seq + 1;
            w.brain.clip = brain::Clip::Move;
            w.brain.state = brain::State::Engaged;
            w.brain.sub = brain::Sub::None;
            w.brain.attack = brain::Attack::None;
            if (drive == Drive::Goto) {
                o.order.kind = move::Order::Kind::Goto;
                o.order.gait = drive_gait;
                o.order.gx = float(goal[0] - w.walk.ox);
                o.order.gy = float(goal[1] - w.walk.oy);
            } else if (drive == Drive::Back) {
                o.order.kind = move::Order::Kind::Back;
            }
            o.target = seen.empty() ? 0 : seen[0].id;
        } else {
            brain::In in;
            in.dt = dt;
            in.x = ss.x;
            in.y = ss.y;
            in.yaw = ss.yaw;
            in.standing = w.mover.gait == move::Gait::Stand;
            in.blocked = w.blocked;
            in.hp_frac = w.spawn_hp > 0.0f ? info.hp / w.spawn_hp : 1.0f;
            if (w.room) {
                w.params.room_cx = float(w.room_wx - w.walk.ox);
                w.params.room_cy = float(w.room_wy - w.walk.oy);
            }
            in.players = seen.data();
            in.count = int(seen.size());
            o = w.brain.step(in, w.params);
        }
        // asleep: who it sees, every 5 s (a dragon that does not wake says why)
        if (o.state == brain::State::Sleeping && (w.asleep_log -= dt) <= 0.0) {
            w.asleep_log = 5.0;
            float nearest = -1.0f;
            for (const brain::Player& bp : seen) {
                const float d = std::sqrt((bp.x - ss.x) * (bp.x - ss.x) + (bp.y - ss.y) * (bp.y - ss.y));
                if (nearest < 0.0f || d < nearest) nearest = d;
            }
            m.info("draconix: dragon %lld asleep: %zu player id(s) in the map, %zu read (%d refused), nearest %.1f blocks; it wakes when %d are within %.0f%s",
                   (long long)info.id, player_ids.size(), seen.size(), players_refused, double(nearest), w.params.wake_players, double(w.params.wake_radius),
                   manual ? " (brain off: `dragon brain on`)" : "");
        }
        if (o.state != w.logged_state) {
            m.info("draconix: brain %lld %s -> %s (%d player(s), target %lld), hp %.1f of %.1f, refill wait %.2f s", (long long)info.id,
                   brain::state_name(w.logged_state), brain::state_name(o.state), int(seen.size()), (long long)o.target, double(info.hp),
                   double(w.spawn_hp), w.heal_wait);
            w.logged_state = o.state;
        }
        // an attack starts: where the target is, for the log (the serial number names this attack in the lines that follow)
        if (o.attack != w.logged_attack) {
            w.logged_attack = o.attack;
            if (o.attack != brain::Attack::None) {
                static const char* const names[4] = {"none", "bite", "flame", "leap"};
                const unsigned n = ++w.attack_n[int(o.attack) & 3];
                float d = -1.0f, a = 0.0f;
                for (const brain::Player& bp : seen)
                    if (bp.id == o.target) {
                        d = std::sqrt((bp.x - ss.x) * (bp.x - ss.x) + (bp.y - ss.y) * (bp.y - ss.y));
                        a = dragon::wrap180(dragon::yaw_to(bp.x - ss.x, bp.y - ss.y) - ss.yaw);
                    }
                m.info("draconix: attack %s %u of %lld starts: target %.1f blocks off, %.0f degrees off its line, %.1f from its home, speed %.2f",
                       names[int(o.attack) & 3], n, (long long)info.id, d, a, std::sqrt(ss.x * ss.x + ss.y * ss.y), ss.speed);
            }
        }
        // the leap: the fall starts over the landing spot
        if (o.place) {
            ss.x = o.place_x;
            ss.y = o.place_y;
            ss.yaw = o.place_yaw;
            ss.speed = 0.0f;
            ss.turn = 0.0f;
            w.mover = move::Mover{};
            const dragon::Ground g = leap_ground(w.walk.ox + double(ss.x), w.walk.oy + double(ss.y), players, o.target, ss.z);
            if (g.ok) {
                ss.z = g.top;
                dragon::put_on(ss, g.top);
            }
            w.land_z = g.ok ? double(g.top) : double(ss.z);
            m.info("draconix: leap of %lld comes down at %.1f %.1f (from its home), ground %.2f, facing %.1f", (long long)info.id, ss.x, ss.y, ss.z, ss.yaw);
        }
        // the steering, on the clips' own arcs
        struct Terrain {
            Draconix* self;
            float zfrom;
            double ox, oy;
            dragon::Ground operator()(float x, float y) { return self->ground_at(ox + double(x), oy + double(y), zfrom, 40); }
        } terrain{this, ss.z + 3.0f, w.walk.ox, w.walk.oy};   // a step up is at most half a block (steer.hpp)
        const float y0 = ss.y, x0 = ss.x;
        const dragon::SteerResult sr = o.air ? dragon::SteerResult::Arrived : move::move_step(ss, w.mover, o.order, dt, terrain, steer, tuning.scale);
        w.blocked = sr == dragon::SteerResult::Blocked;
        // an attack's wind-up: the body keeps turning to the target, on top of what is left of its walk
        if (o.face && !o.air) move::face_step(ss, w.face_turn, o.face_x, o.face_y, o.face_rate, dt);
        else w.face_turn = 0.0f;
        if (manual) {
            const bool was_driven = drive != Drive::None;
            if (drive == Drive::Goto && sr == dragon::SteerResult::Arrived) drive = Drive::None;
            if (drive == Drive::Back) {
                back_left -= std::sqrt((ss.x - x0) * (ss.x - x0) + (ss.y - y0) * (ss.y - y0));
                if (back_left <= 0.0f || sr == dragon::SteerResult::Blocked) drive = Drive::None;
            }
            const bool arrived = was_driven && drive == Drive::None;
            if (w.mover.gait != move::Gait::Stand && (++log_tick % 25 == 1 || arrived))
                m.info("draconix: walk %lld result %d at %.2f %.2f (from the origin) ground z %.2f yaw %.1f speed %.2f turn %.1f", (long long)info.id,
                       arrived ? 0 : int(sr), ss.x, ss.y, ss.z, ss.yaw, ss.speed, ss.turn);
        }
        // the creature's place: set every tick with the velocity zeroed, so nothing else moves the dragon; in the leap it is
        // lifted and held back as the clips' headers say
        dragon::fade_step(ss, dt);
        // invulnerable outside the fully awake state, unstoppable always. A den's dragon is kept from the game's despawn at all times, and
        // any dragon in the air: with no player in its threat map the game deletes a creature 220 blocks from every player, and a player
        // who died in the fight respawns that far away (the den's dragon vanished mid-fight, to be made again at full hp with the vanilla
        // Dragon showing until its body attached). Kept, it gives up, goes home and heals as it does when the player leaves. The leap
        // takes it nearly 200 blocks up. Set before it is lifted; a loader that refuses that bit gets the rest.
        const uint32_t base = KY_CREATURE_UNSTOPPABLE | (o.invulnerable ? KY_CREATURE_INVULNERABLE : 0u);
        const uint32_t flags = base | (o.air || w.den >= 0 ? KY_CREATURE_NO_DESPAWN : 0u);
        if (flags != w.flags) {
            KyubuResult r = m.creature_set_flags(w.h, flags);
            if (r != KY_OK && flags != base) r = m.creature_set_flags(w.h, base);
            if (r == KY_OK) {
                if ((flags ^ w.flags) & KY_CREATURE_INVULNERABLE)
                    m.info("draconix: dragon %lld is %s", (long long)info.id, o.invulnerable ? "invulnerable" : "vulnerable");
                if ((flags ^ w.flags) & KY_CREATURE_NO_DESPAWN && w.den >= 0)
                    m.info("draconix: dragon %lld is %s the game's despawn", (long long)info.id, (flags & KY_CREATURE_NO_DESPAWN) ? "kept from" : "no longer kept from");
                w.flags = flags;
            }
        }
        int64_t pos[3];
        w.walk.creature_pos(pos);
        if (o.air) {
            const float r = ss.yaw * 0.017453292519943295f;
            pos[0] -= int64_t(double(-std::sin(r)) * o.back_vox * tuning.scale * 65536.0);
            pos[1] -= int64_t(double(std::cos(r)) * o.back_vox * tuning.scale * 65536.0);
            pos[2] += int64_t(double(o.lift_vox) * tuning.scale * 65536.0);
        }
        m.creature_teleport(w.h, pos);
        m.creature_set_yaw(w.h, ss.yaw);
        // out of the fight (from the moment it gives up), its hp goes back to full. Written straight into the creature: a heal through
        // the game's hit path with no attacker faults (cube::World::hitCreature tells the victim's allies about the attacker, and
        // creatures_are_enemies reads the null one), and the sleeper is invulnerable, which cuts a hit to nothing anyway.
        w.heal_wait -= dt;
        if (o.refill && w.spawn_hp > 0.0f && info.hp > 0.0f && info.hp < w.spawn_hp - 0.5f && w.heal_wait <= 0.0) {
            w.heal_wait = 1.0;
            const KyubuResult r = set_hp(w.h, w.spawn_hp);
            if (r == KY_OK) {
                m.info("draconix: dragon %lld %s: hp %.1f -> %.1f (refilled)", (long long)info.id, brain::state_name(o.state), info.hp, w.spawn_hp);
            } else {
                m.warn("draconix: dragon %lld not refilled: hp %.1f -> %d", (long long)info.id, info.hp, int(r));
            }
        }
        // the look, as the clients run it, so the volumes are where the body is drawn
        const move::Pick pk = move::pick_of(ss, w.mover, tuning.scale);
        const char* clip = o.clip == brain::Clip::Move ? move::clip_of(pk) : brain::clip_name(o.clip);
        const int64_t* target_pos = nullptr;
        for (const PlayerInfo& p : players)
            if (p.id == o.target) target_pos = p.pos;
        for (const PlayerInfo& p : pets)
            if (p.id == o.target) target_pos = p.pos;
        const look::Offsets offs = look_step(w.look, pos, ss.yaw, clip, o.clip_ms, target_pos, dt);
        KyubuCreatureInfo at = info;
        for (int k = 0; k < 3; ++k) at.pos[k] = pos[k];
        attack_moments(w, at, o, offs);
        circles_step(w, o.state != brain::State::Engaged || !(info.hp > 0.0f), float(dt));
        if (o.mark) {
            const dragon::Ground g = leap_ground(w.walk.ox + double(o.land_x), w.walk.oy + double(o.land_y), players, o.target, ss.z);
            w.land_z = g.ok ? double(g.top) : double(ss.z);
            m.info("draconix: leap of %lld will land at %.1f %.1f (from its home), ground %.2f (leap %u)", (long long)info.id, o.land_x, o.land_y, w.land_z,
                   w.attack_n[3]);
        }
        // the state for the clients: on a change, and four times a second
        state::StateMsg msg = {};
        msg.id = info.id;
        msg.target = o.target;
        msg.land[0] = int64_t((w.walk.ox + double(o.land_x)) * 65536.0);
        msg.land[1] = int64_t((w.walk.oy + double(o.land_y)) * 65536.0);
        msg.land[2] = int64_t(w.land_z * 65536.0);
        msg.clip_ms = o.clip_ms;
        msg.seq = o.seq;
        msg.state = uint8_t(o.state);
        msg.sub = uint8_t(o.sub);
        msg.clip = uint8_t(o.clip);
        msg.gait = uint8_t(pk.gait);
        msg.variant = pk.variant;
        msg.color = w.variant;
        msg.flags = uint8_t((o.flame_on ? state::kFlameOn : 0) | (o.marked ? state::kMarked : 0) | (o.invulnerable ? state::kInvulnerable : 0));
        msg.attack = uint8_t(o.attack);
        msg.rate = o.rate;
        msg.bites = w.bites;
        w.since_told += dt;
        const bool change = !w.told_any || state::changed(w.told, msg);
        if (change || w.since_told >= state::kResendS) {
            m.send(state::kChannel, KY_CONN_ALL_CLIENTS,std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&msg), sizeof msg));
            if (change)
                m.info("draconix: state %lld %s sub %d clip %s seq %u at %.0f ms target %lld at %.2f %.2f yaw %.1f speed %.2f", (long long)info.id,
                       brain::state_name(o.state), int(o.sub), clip, unsigned(o.seq), o.clip_ms, (long long)o.target, ss.x, ss.y, ss.yaw, ss.speed);
            w.told = msg;
            w.told_any = true;
            w.since_told = 0;
        }
    }
};

}  // namespace

KYUBU_MOD("draconix", KY_SIDE_CLIENT | KY_SIDE_SERVER, Draconix)
