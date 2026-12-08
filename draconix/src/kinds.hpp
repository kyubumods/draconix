// draconix: the mod's creature kinds ([[creature_kind]] in mod.toml). A creature of one is spawned by its id; its type number is the
// loader's, and a world or a server can number it differently, so the numbers are read at run time. No game access.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dragon::kinds {

enum class Kind : uint8_t { Dragon = 0, BlackDragon, Pet, BlackPet, Egg, BlackEgg, None };
constexpr size_t kCount = size_t(Kind::None);

// By Kind: the id (for KyubuSpawn.kind) and the body the manifest gives it. The red boss wears the darker red pieces.
constexpr const char* kIds[kCount] = {"draconix:dragon",           "draconix:black_dragon", "draconix:dragon_pet",
                                      "draconix:black_dragon_pet", "draconix:dragon_egg",   "draconix:black_dragon_egg"};
constexpr const char* kBodies[kCount] = {"dark_dragon", "black_dragon", "dragon_pet", "black_dragon_pet", "dragon_egg", "black_dragon_egg"};

constexpr const char* id_of(Kind k) { return k < Kind::None ? kIds[size_t(k)] : ""; }
constexpr bool is_boss(Kind k) { return k == Kind::Dragon || k == Kind::BlackDragon; }
constexpr bool is_pet(Kind k) { return k == Kind::Pet || k == Kind::BlackPet; }
constexpr bool is_egg(Kind k) { return k == Kind::Egg || k == Kind::BlackEgg; }
// The colour (tuning.hpp's Variant: 0 red, 1 black).
constexpr uint8_t variant_of(Kind k) { return k == Kind::BlackDragon || k == Kind::BlackPet || k == Kind::BlackEgg ? 1 : 0; }
constexpr Kind boss_of(uint8_t variant) { return variant == 1 ? Kind::BlackDragon : Kind::Dragon; }
constexpr Kind pet_of(uint8_t variant) { return variant == 1 ? Kind::BlackPet : Kind::Pet; }
constexpr Kind egg_of(uint8_t variant) { return variant == 1 ? Kind::BlackEgg : Kind::Egg; }

inline Kind kind_of_id(const char* id) {
    for (size_t i = 0; id && i < kCount; ++i)
        if (std::strcmp(id, kIds[i]) == 0) return Kind(i);
    return Kind::None;
}

// The type numbers of this world, 0 for a kind it has none for.
struct Numbers {
    uint32_t n[kCount] = {};
    uint32_t of(Kind k) const { return k < Kind::None ? n[size_t(k)] : 0u; }
    Kind kind(uint32_t type) const {
        for (size_t i = 0; type && i < kCount; ++i)
            if (n[i] == type) return Kind(i);
        return Kind::None;
    }
    bool operator==(const Numbers& o) const { return std::memcmp(n, o.n, sizeof n) == 0; }
    bool operator!=(const Numbers& o) const { return !(*this == o); }
};

}  // namespace dragon::kinds
