// draconix: the creature kinds (src/kinds.hpp) against mod.toml, and the numbers read at run time. No game.
#include "doctest.h"

#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "egg/growth.hpp"
#include "egg/place.hpp"
#include "kinds.hpp"
#include "tuning.hpp"
#include "walk.hpp"

using namespace dragon;
using kinds::Kind;

namespace {
// The manifest's lines as `key = value`, one map for the top table and one for each [[creature_kind]]. (Not toml.hpp: the loader's
// rig code in this program builds it with its own settings, and a second build of it breaks both.)
using Table = std::map<std::string, std::string>;
std::vector<Table> manifest_tables() {
    std::ifstream f(std::string(DB_MOD_DIR) + "/mod.toml", std::ios::binary);
    std::vector<Table> out(1);
    std::string line;
    bool kind = true;   // the top table
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line[0] == '[') {
            kind = line == "[[creature_kind]]";
            if (kind) out.push_back({});
            continue;
        }
        const size_t eq = line.find('=');
        if (!kind || eq == std::string::npos || line[0] == '#') continue;
        std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        key.erase(key.find_last_not_of(' ') + 1);
        value.erase(0, value.find_first_not_of(' '));
        if (!value.empty() && value[0] == '"') value = value.substr(1, value.rfind('"') - 1);
        out.back()[key] = value;
    }
    return out;
}
std::vector<double> numbers_of(const std::string& list) {
    std::vector<double> out;
    const char* p = list.c_str();
    while (*p) {
        char* end = nullptr;
        const double v = std::strtod(p, &end);
        if (end == p) ++p;
        else out.push_back(v), p = end;
    }
    return out;
}
}  // namespace

TEST_CASE("kinds: mod.toml declares the six kinds the code names") {
    std::vector<Table> all = manifest_tables();
    CHECK(all[0]["kyubu"] == "^1.7");
    CHECK(all[0]["gate"] == "true");
    REQUIRE(all.size() == 1 + kinds::kCount);
    for (size_t i = 0; i < kinds::kCount; ++i) {
        const Kind k = Kind(i);
        Table d;
        for (size_t e = 1; e < all.size(); ++e)
            if ("draconix:" + all[e]["id"] == kinds::id_of(k)) d = all[e];
        INFO(kinds::id_of(k));
        REQUIRE_FALSE(d.empty());
        CHECK(d["body"] == kinds::kBodies[i]);
        CHECK(d["name"].size() <= 15);   // cube::CreatureData.name is char[16]
        CHECK_FALSE(d["name"].empty());
        CHECK(d["like"] == (kinds::is_egg(k) ? "egg" : "dragon"));   // the combat stats the game's type gave
        CHECK(d["clip"] == (kinds::is_boss(k) ? "sleep" : kinds::is_pet(k) ? "idle" : "still"));
        const float scale = kinds::is_boss(k) ? kBossScale : kinds::is_pet(k) ? kPetScale : egg::kBlocksPerVoxel;
        CHECK(std::strtod(d["scale"].c_str(), nullptr) == doctest::Approx(scale).epsilon(0.001));
        // the box: the boss's, a level 1 pet's, the egg's
        float box[3] = {walk::kBoxSize[0], walk::kBoxSize[1], walk::kBoxSize[2]};
        if (kinds::is_pet(k)) {
            box[0] = box[1] = pet::box_width_at(1);
            box[2] = float(2.0 * walk::kStandLift * double(body_ratio(pet::scale_at(1, kPetScale))));
        }
        if (kinds::is_egg(k))
            for (int a = 0; a < 3; ++a) box[a] = egg::kBox[a];
        const std::vector<double> size = numbers_of(d["size"]);
        REQUIRE(size.size() == 3);
        for (size_t a = 0; a < 3; ++a) CHECK(size[a] == doctest::Approx(box[a]).epsilon(0.005));
    }
    // the boss's names are the health bar's
    CHECK(std::string(display_name(kinds::variant_of(Kind::BlackDragon))) == "Black Dragon");
    CHECK(std::string(display_name(kinds::variant_of(Kind::Dragon))) == "Dragon");
}

TEST_CASE("kinds: a colour picks its kind, and a type number reads back") {
    for (uint8_t v = 0; v < 2; ++v) {
        CHECK(kinds::variant_of(kinds::boss_of(v)) == v);
        CHECK(kinds::variant_of(kinds::pet_of(v)) == v);
        CHECK(kinds::variant_of(kinds::egg_of(v)) == v);
        CHECK(kinds::is_boss(kinds::boss_of(v)));
        CHECK(kinds::is_pet(kinds::pet_of(v)));
        CHECK(kinds::is_egg(kinds::egg_of(v)));
    }
    CHECK(kinds::kind_of_id("draconix:black_dragon_pet") == Kind::BlackPet);
    CHECK(kinds::kind_of_id("other:dragon") == Kind::None);
    CHECK(kinds::kind_of_id(nullptr) == Kind::None);

    kinds::Numbers n;
    CHECK(n.kind(0) == Kind::None);    // a world with no number for a kind
    CHECK(n.kind(101) == Kind::None);
    for (size_t i = 0; i < kinds::kCount; ++i) n.n[i] = uint32_t(156 + i);
    CHECK(n.kind(156) == Kind::Dragon);
    CHECK(n.of(Kind::BlackPet) == 159);
    CHECK(n.kind(159) == Kind::BlackPet);
    CHECK(n.kind(101) == Kind::None);   // the game's Dragon is not one of them
    CHECK(n.kind(0) == Kind::None);
}
