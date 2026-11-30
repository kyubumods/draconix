// draconix: the egg items, the roll and the drop queue (src/egg/egg.hpp). No game.
#include "doctest.h"

#include <cstdint>
#include <vector>

#include "egg/egg.hpp"
#include "tuning.hpp"

using namespace dragon;

TEST_CASE("egg: a red dragon drops the red egg and a black dragon the black one") {
    const egg::Item red = egg::item_of(uint8_t(Variant::Red));
    const egg::Item black = egg::item_of(uint8_t(Variant::Black));
    CHECK(red.type == 1);
    CHECK(red.sub_type == 64);
    CHECK(black.type == 1);
    CHECK(black.sub_type == 65);
    // eggs of one colour stack: level 1, modifier 0, material 0, rarity 0
    for (const egg::Item& i : {red, black}) {
        CHECK(i.level == 1);
        CHECK(i.modifier == 0);
        CHECK(i.material == 0);
        CHECK(i.rarity == 0);
    }
    CHECK(egg::is_egg(1, 64));
    CHECK(egg::is_egg(1, 65));
    CHECK_FALSE(egg::is_egg(1, 5));    // the game's own consumables
    CHECK_FALSE(egg::is_egg(19, 64));  // not a pet item
    CHECK(egg::variant_of(64) == 0);
    CHECK(egg::variant_of(65) == 1);
}

TEST_CASE("egg: the roll") {
    CHECK(Tuning().egg_chance == doctest::Approx(0.20f));
    // the edges of the unit interval: the chance is the share of rolls below it
    CHECK(egg::wins(0.0f, 0.20f));
    CHECK(egg::wins(0.199f, 0.20f));
    CHECK_FALSE(egg::wins(0.20f, 0.20f));
    CHECK_FALSE(egg::wins(0.999f, 0.20f));
    // a chance of 1 (set for testing) always drops, 0 never
    CHECK(egg::wins(0.0f, 1.0f));
    CHECK(egg::wins(0.99999994f, 1.0f));
    CHECK_FALSE(egg::wins(0.0f, 0.0f));
    CHECK_FALSE(egg::wins(0.5f, -1.0f));
    CHECK(egg::wins(0.99f, 2.0f));
}

TEST_CASE("egg: the generator stays in [0, 1) and drops about a fifth of the kills") {
    egg::Roller r(12345u);
    int wins = 0;
    const int n = 20000;
    for (int i = 0; i < n; ++i) {
        const float u = r.unit();
        REQUIRE(u >= 0.0f);
        REQUIRE(u < 1.0f);
        if (egg::wins(u, 0.20f)) ++wins;
    }
    CHECK(wins > n * 0.18);
    CHECK(wins < n * 0.22);
    egg::Roller zero(0u);   // a zero seed would stay at zero forever
    CHECK(zero.next() != 0u);
}

TEST_CASE("egg: a drop waits for its zone and is made once") {
    egg::DropQueue q;
    const int64_t pos[3] = {65536 * 100, 65536 * 200, 65536 * 30};
    q.add(1, pos);
    REQUIRE(q.size() == 1);
    int calls = 0;
    std::vector<egg::Try> gave;
    auto gave_up = [&](const egg::Drop&, egg::Try t) { gave.push_back(t); };
    // the zone is not loaded for the first three steps (right after a world is entered), then the game takes the drop
    auto attempt = [&](const egg::Drop& d) {
        CHECK(d.variant == 1);
        CHECK(d.pos[0] == pos[0]);
        CHECK(d.pos[1] == pos[1]);
        CHECK(d.pos[2] == pos[2]);
        return ++calls <= 3 ? egg::Try::Retry : egg::Try::Done;
    };
    for (int step = 0; step < 10; ++step) q.pump(attempt, gave_up);
    CHECK(calls == 4);   // not offered again once done
    CHECK(q.size() == 0);
    CHECK(gave.empty());
}

TEST_CASE("egg: a refused drop, and a zone that never loads, are dropped from the queue and reported") {
    const int64_t pos[3] = {0, 0, 0};
    egg::DropQueue q;
    q.add(0, pos);
    std::vector<egg::Try> gave;
    q.pump([](const egg::Drop&) { return egg::Try::Refused; }, [&](const egg::Drop&, egg::Try t) { gave.push_back(t); });
    CHECK(q.size() == 0);
    REQUIRE(gave.size() == 1);
    CHECK(gave[0] == egg::Try::Refused);

    q.add(1, pos);
    gave.clear();
    int steps = 0;
    while (q.size() && steps < egg::kMaxTries + 5) {
        ++steps;
        q.pump([](const egg::Drop&) { return egg::Try::Retry; }, [&](const egg::Drop&, egg::Try t) { gave.push_back(t); });
    }
    CHECK(steps == egg::kMaxTries);
    REQUIRE(gave.size() == 1);
    CHECK(gave[0] == egg::Try::Retry);
}

TEST_CASE("egg: two kills at once make two drops") {
    egg::DropQueue q;
    const int64_t a[3] = {1, 2, 3}, b[3] = {4, 5, 6};
    q.add(0, a);
    q.add(1, b);
    std::vector<int> seen;
    q.pump([&](const egg::Drop& d) { seen.push_back(d.variant); return egg::Try::Done; }, [](const egg::Drop&, egg::Try) {});
    REQUIRE(seen.size() == 2);
    CHECK(seen[0] == 0);
    CHECK(seen[1] == 1);
    CHECK(q.size() == 0);
}
