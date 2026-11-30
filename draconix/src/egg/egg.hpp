// draconix: the two egg items and the drop of one when a dragon dies. No game access: plain structs and
// functions, so the roll, the colour and the retry of a drop can be tested alone.
#pragma once
#include <cstdint>
#include <vector>

namespace dragon::egg {

// Two consumables (cube::ItemData type 1) on `sub_type`s the game does not use (10 and above are free).
// The colour of the egg is the sub_type, so eggs of one colour stack (level 1, modifier 0, material 0).
constexpr int kItemType = 1;
constexpr int kSubRed = 64;
constexpr int kSubBlack = 65;
constexpr int kMaterial = 0;
constexpr const char* kNameRed = "Red Dragon Egg";
constexpr const char* kNameBlack = "Black Dragon Egg";
// The models in the mod's assets/models, and their ids in `kyubu:models`.
constexpr const char* kFileRed = "db-egg-red.cub";
constexpr const char* kFileBlack = "db-egg-black.cub";
constexpr const char* kModelRed = "draconix:egg_red";
constexpr const char* kModelBlack = "draconix:egg_black";

// The colour of a dragon (tuning.hpp's Variant: 0 red, 1 black) as a number, and the colour an egg's sub_type names.
inline int sub_type_of(uint8_t variant) { return variant == 1 ? kSubBlack : kSubRed; }
inline bool is_egg(int type, int sub_type) { return type == kItemType && (sub_type == kSubRed || sub_type == kSubBlack); }
inline int variant_of(int sub_type) { return sub_type == kSubBlack ? 1 : 0; }

// The item a drop gives: the fields of the API's KyubuItem.
struct Item {
    uint8_t type = uint8_t(kItemType);
    uint8_t sub_type = uint8_t(kSubRed);
    uint8_t rarity = 0;
    uint8_t material = uint8_t(kMaterial);
    uint32_t modifier = 0;
    int32_t level = 1;
};
inline Item item_of(uint8_t variant) {
    Item i;
    i.sub_type = uint8_t(sub_type_of(variant));
    return i;
}

// One roll per dragon: `r` is a number from 0 up to but not including 1. A chance of 0 or less never drops, 1 or more always does.
inline bool wins(float r, float chance) { return chance > 0.0f && (chance >= 1.0f || r < chance); }

// A small generator for the roll (xorshift32); the seed must not be 0.
struct Roller {
    uint32_t s = 2463534242u;
    explicit Roller(uint32_t seed = 2463534242u) : s(seed ? seed : 2463534242u) {}
    uint32_t next() {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
    float unit() { return float(next() >> 8) * (1.0f / 16777216.0f); }   // 24 bits: 0 up to 1, never 1
};

// The drops waiting for a World step. world_drop_item works only inside a step, and answers "the zone is not loaded" for a moment right
// after a world is entered: a drop is tried at each step until the game takes it, up to kMaxTries steps.
constexpr int kMaxTries = 600;   // about 30 s of World steps

struct Drop {
    uint8_t variant = 0;
    int64_t pos[3] = {0, 0, 0};   // world units, 65,536 to a block
    int tries = 0;
};

enum class Try { Done, Retry, Refused };   // what one attempt said: dropped, not yet (zone not loaded), never (a bad call)

class DropQueue {
public:
    void add(uint8_t variant, const int64_t pos[3]) {
        Drop d;
        d.variant = variant;
        for (int k = 0; k < 3; ++k) d.pos[k] = pos[k];
        q_.push_back(d);
    }
    size_t size() const { return q_.size(); }
    void clear() { q_.clear(); }

    // Offers each waiting drop to `attempt(const Drop&)`, once. A drop leaves the queue when it is done, refused, or at its kMaxTries'th
    // retry. `gave_up` is told of the last (the caller logs it).
    template <class Attempt, class GaveUp>
    void pump(Attempt attempt, GaveUp gave_up) {
        for (size_t i = 0; i < q_.size();) {
            Drop& d = q_[i];
            const Try t = attempt(static_cast<const Drop&>(d));
            if (t == Try::Retry && ++d.tries < kMaxTries) {
                ++i;
                continue;
            }
            if (t != Try::Done) gave_up(static_cast<const Drop&>(d), t);
            q_.erase(q_.begin() + long(i));
        }
    }

private:
    std::vector<Drop> q_;
};

}  // namespace dragon::egg
