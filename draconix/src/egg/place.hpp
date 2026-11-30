// draconix: the egg in the world. No game access: the wire messages, the wobble, the limit of eggs out, the
// server's hit counter and the book of eggs owed back to a placer. The game calls are in main.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "egg.hpp"

namespace dragon::egg {

constexpr const char* kPlaceChannel = "draconix:egg_place";   // client -> server: PlaceMsg
constexpr const char* kStateChannel = "draconix:egg_state";   // server -> clients: EggMsg

// The egg creature: the game's Egg entity (cube::EntityType 24), a target (hostile type 6) the players can hit, still.
constexpr uint32_t kEntityType = 24;
constexpr uint8_t kHostileType = 6;
// The hit box in blocks and the body's scale: the model is 24 voxels tall for 1.6 blocks. The rig lowers the shell by half its
// height so that the creature's position (the centre of its box) is the shell's centre.
constexpr float kBox[3] = {1.2f, 1.2f, 1.6f};
constexpr float kBlocksPerVoxel = 1.6f / 24.0f;
constexpr float kHalfHeightVoxels = 12.0f;
// The game's full hp is raised by this factor so that no single hit kills the egg: the server counts a hit by the hp it took and heals
// the egg again (a hit of a level-1000 player does less than 1e4 of a level-1 egg's hp).
constexpr float kHpMultiplier = 10000.0f;
// A creature at hp 0 is bursted by the game as soon as it is drawn: the server waits this many seconds after the break message so that
// the clients have taken the body's size down first (see main.cpp, egg_tick).
constexpr double kKillDelayS = 0.3;

// The client's order. pos is the player's feet, world units (65,536 to a block). 32 bytes.
struct PlaceMsg {
    int64_t pos[3];
    float yaw;
    uint8_t variant;   // dragon::Variant: the egg's colour
    uint8_t reserved[3];
};
static_assert(sizeof(PlaceMsg) == 32, "PlaceMsg layout");

// The server's news of an egg. `mine` is 1 in the message sent to the placer's connection alone.
struct EggMsg {
    int64_t id;
    uint8_t variant;
    uint8_t what;    // What
    uint8_t mine;
    uint8_t reserved;
    uint16_t hits;   // the hit counter after this news
    uint16_t pad;
};
enum What : uint8_t { Placed = 0, Hit = 1, Broken = 2, Refused = 3 };   // Refused: the game would not spawn the egg, so the client gives it back
static_assert(sizeof(EggMsg) == 16, "EggMsg layout");

// ---- the hatch
constexpr const char* kHatchChannel = "draconix:egg_hatch";   // server -> clients: HatchMsg, when the egg breaks

// The pet item a hatched egg gives: type 19 (a pet), the Dragon entity (101), the colour in `material` (0 red, 1 black), level 1, xp 0.
constexpr int kPetType = 19;
constexpr int kPetSubType = 101;
constexpr const char* kPetNameRed = "Red Dragon";     // the game writes "Pet: " before it
constexpr const char* kPetNameBlack = "Black Dragon";
inline Item pet_item_of(uint8_t variant) {
    Item i;
    i.type = uint8_t(kPetType);
    i.sub_type = uint8_t(kPetSubType);
    i.material = variant ? 1 : 0;
    return i;
}
inline bool is_dragon_pet_item(int type, int sub_type) { return type == kPetType && sub_type == kPetSubType; }

// The server's news that the egg broke: who gets the pet and where the egg stood (its feet, world units; 65,536 to a block). 48 bytes.
struct HatchMsg {
    int64_t egg;
    int64_t breaker;   // the creature id of the player the pet goes to
    int64_t pos[3];
    float yaw;
    uint8_t variant;
    uint8_t reserved[3];
};
static_assert(sizeof(HatchMsg) == 48, "HatchMsg layout");

// A creature's threat map (attacker id -> threat) as read at one tick.
struct ThreatEntry {
    int64_t who = 0;
    float threat = 0.0f;
};

// The creature whose hit took the egg's last hp: the one whose threat grew most between the last tick and this one. A hit adds to the
// hitter's threat (damage x 2 + 0.01), and the egg is healed every tick, so what grew in the tick of the break is the killing hit. 0 when
// nothing grew.
inline int64_t last_hitter(const std::vector<ThreatEntry>& before, const std::vector<ThreatEntry>& now) {
    int64_t best = 0;
    float most = 0.0f;
    for (const ThreatEntry& n : now) {
        float was = 0.0f;
        for (const ThreatEntry& b : before)
            if (b.who == n.who) was = b.threat;
        if (n.threat - was > most) {
            most = n.threat - was;
            best = n.who;
        }
    }
    return best;
}

// Whose pet a creature is, from the players' (player id, pet id) pairs.
struct Owned {
    int64_t owner = 0;
    int64_t pet = 0;
};

// The player the pet goes to: the hitter when it is a player, the hitter's owner when it is a player's pet; else the placer.
inline int64_t breaker_of(int64_t hitter, const std::vector<int64_t>& players, const std::vector<Owned>& pets, int64_t placer) {
    for (int64_t p : players)
        if (p == hitter && hitter != 0) return p;
    for (const Owned& o : pets)
        if (o.pet == hitter && hitter != 0) return o.owner;
    return placer;
}

// `duration = N` (ms) of a clip's text; 0 when it has none.
inline int clip_duration_ms(const std::string& text) {
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        if (line.rfind("duration", 0) != 0) continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) return 0;
        return std::atoi(line.c_str() + eq + 1);
    }
    return 0;
}

// ---- the wobble
struct Wobble {
    float hz0 = 2.5f;
    float k = 0.35f;
    float deg = 12.0f;
    float seconds = 0.8f;
};

// The rate after `count` hits in a row: faster with each. Count 0 has no wobble.
inline float wobble_hz(const Wobble& w, int count) { return count < 1 ? 0.0f : w.hz0 * (1.0f + w.k * float(count - 1)); }

// The roll in degrees `since` seconds after the last hit: a sine at the rate, fading linearly to 0 at `seconds`.
inline float wobble_deg(const Wobble& w, int count, float since) {
    if (count < 1 || since < 0.0f || since >= w.seconds || w.seconds <= 0.0f) return 0.0f;
    return w.deg * (1.0f - since / w.seconds) * std::sin(6.2831853f * wobble_hz(w, count) * since);
}

// One egg as a client sees it: the hit counter and the time since the last hit. A new hit restarts the timer; a wobble that has run out
// (`seconds`) leaves the counter at 0 again, so "three hits in a row" means three within a wobble of one another.
struct WobbleClock {
    int count = 0;
    float since = 0.0f;
    void hit(int hits_now) {
        count = hits_now < 1 ? 1 : hits_now;
        since = 0.0f;
    }
    float step(const Wobble& w, float dt) {
        since += dt;
        if (since >= w.seconds) {
            count = 0;
            return 0.0f;
        }
        return wobble_deg(w, count, since);
    }
};

// ---- the eggs a player has out (client side): at most `max`
struct Out {
    struct Egg {
        int64_t id = 0;
        uint8_t variant = 0;
        std::string owner;   // the character that placed it (its bags are given the egg back)
    };
    std::vector<Egg> eggs;

    size_t count() const { return eggs.size(); }
    bool may_place(int max) const { return max > 0 && int(eggs.size()) < max; }
    bool has(int64_t id) const {
        for (const Egg& e : eggs)
            if (e.id == id) return true;
        return false;
    }
    void add(int64_t id, uint8_t variant, const std::string& owner) {
        if (!has(id)) eggs.push_back({id, variant, owner});
    }
    // The egg broke: it is not coming back.
    bool broke(int64_t id) {
        for (size_t i = 0; i < eggs.size(); ++i)
            if (eggs[i].id == id) {
                eggs.erase(eggs.begin() + long(i));
                return true;
            }
        return false;
    }
    // Takes the eggs the world no longer has (`present(id)` false) out of the list and calls `left(Egg)` for each: they left unbroken.
    template <class Present, class Left>
    void prune(Present present, Left left) {
        for (size_t i = 0; i < eggs.size();) {
            if (present(eggs[i].id)) {
                ++i;
                continue;
            }
            const Egg e = eggs[i];
            eggs.erase(eggs.begin() + long(i));
            left(e);
        }
    }
};

// ---- the server's hit counter. `full` is the egg's hp when it is whole; a drop below it is a hit.
struct Counter {
    float full = 0.0f;
    int hits = 0;
    bool broken = false;
    // The hp read this tick: returns what happened. A hit counts once however much it took (a tick with two hits counts one).
    enum class Step { None, Hit, Break };
    Step step(float hp, int hits_to_break) {
        if (broken || full <= 0.0f || hp >= full - 0.5f) return Step::None;
        ++hits;
        if (hits >= hits_to_break) {
            broken = true;
            return Step::Break;
        }
        return Step::Hit;
    }
};

// ---- the eggs owed back to a character (an egg that left the world unbroken while its placer was not in it)
// One line per egg: "<character name>\t<variant>\n". Names have no tab or newline.
struct Book {
    struct Entry {
        std::string name;
        uint8_t variant = 0;
    };
    std::vector<Entry> owed;

    void add(const std::string& name, uint8_t variant) { owed.push_back({name, variant}); }
    // Takes the eggs owed to `name` out of the book and returns them.
    std::vector<Entry> take(const std::string& name) {
        std::vector<Entry> got;
        for (size_t i = 0; i < owed.size();) {
            if (owed[i].name == name) {
                got.push_back(owed[i]);
                owed.erase(owed.begin() + long(i));
            } else {
                ++i;
            }
        }
        return got;
    }
    std::string text() const {
        std::string s;
        for (const Entry& e : owed) {
            std::string n = e.name;
            for (char& c : n)
                if (c == '\t' || c == '\n' || c == '\r') c = ' ';
            s += n + '\t' + char('0' + (e.variant ? 1 : 0)) + '\n';
        }
        return s;
    }
    static Book parse(const std::string& s) {
        Book b;
        size_t at = 0;
        while (at < s.size()) {
            size_t end = s.find('\n', at);
            if (end == std::string::npos) end = s.size();
            std::string line = s.substr(at, end - at);
            at = end + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t tab = line.rfind('\t');
            if (tab == std::string::npos || tab + 2 != line.size() || (line[tab + 1] != '0' && line[tab + 1] != '1')) continue;
            b.add(line.substr(0, tab), uint8_t(line[tab + 1] - '0'));
        }
        return b;
    }
};

// ---- the flakes: the colours of each egg, as the Animator preview draws them (the five colours of the egg's scales)
struct Palette {
    float rgb[5][3];
};
inline const Palette& palette_of(uint8_t variant) {
    static const Palette red = {{{120 / 255.f, 22 / 255.f, 24 / 255.f}, {186 / 255.f, 40 / 255.f, 36 / 255.f}, {166 / 255.f, 30 / 255.f, 30 / 255.f},
                                  {210 / 255.f, 58 / 255.f, 46 / 255.f}, {214 / 255.f, 92 / 255.f, 80 / 255.f}}};
    static const Palette black = {{{30 / 255.f, 30 / 255.f, 33 / 255.f}, {48 / 255.f, 48 / 255.f, 52 / 255.f}, {41 / 255.f, 41 / 255.f, 45 / 255.f},
                                   {57 / 255.f, 57 / 255.f, 62 / 255.f}, {70 / 255.f, 70 / 255.f, 77 / 255.f}}};
    return variant ? black : red;
}
// What the two effects throw: a chip on each hit, a burst at the break.
struct FlakeShape {
    uint32_t count;
    float speed;
    float life;
    uint32_t seed;
};
constexpr FlakeShape kChip = {6, 2.4f, 0.9f, 11};
// The egg's hit sound, the same-pitch crack at 1.56x (assets/sounds/egg_hit.wav; a name is 15 characters at most).
constexpr const char* kHitSound = "egg_hit.wav";
// The sound of the last hit, when the shell breaks (assets/sounds/egg_break.wav).
constexpr const char* kBreakSound = "egg_break.wav";
constexpr FlakeShape kBurst = {24, 4.2f, 1.3f, 23};

// ---- the egg's rig and clip texts (a body of one piece): the shell turns about its bottom for the wobble
inline std::string rig_text(const char* model_file) {
    return std::string("name = \"dragon egg\"\n\n"
                       "[[node]]\nname = \"stage\"\nsteps = [[\"translate\", 0, 0, -12]]\n\n"
                       "[[node]]\nname = \"egg\"\nparent = \"stage\"\nsteps = [[\"rot_y\", \"root.rot.y\"]]\n\n"
                       "[[node]]\nname = \"egg_m\"\nparent = \"egg\"\nmodel = \"") +
           model_file + "\"\nsteps = [[\"translate\", 0, 0, 12]]\n";
}
inline const char* clip_text() {
    return "duration = 1000\nend = \"loop\"\nblend_in = 0\nblend_out = 0\n\n"
           "[[track]]\npart = \"root\"\nchannel = \"rot\"\nmode = \"add\"\nkeys = [\n"
           "  { t = 0.0, v = [0.0, 0.0, 0.0] },\n  { t = 1.0, v = [0.0, 0.0, 0.0] },\n]\n";
}

}  // namespace dragon::egg
