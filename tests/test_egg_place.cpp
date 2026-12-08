// draconix: the wobble, the eggs a player has out, the server's hit counter and the book of eggs
// owed back (src/egg/place.hpp). No game.
#include "doctest.h"

#include <cmath>
#include <string>

#include "egg/place.hpp"

using namespace dragon::egg;

TEST_CASE("egg: the wobble gets faster with each hit and fades to still") {
    const Wobble w;
    CHECK(wobble_hz(w, 0) == 0.0f);
    CHECK(wobble_hz(w, 1) == doctest::Approx(2.5f));
    CHECK(wobble_hz(w, 2) == doctest::Approx(3.375f));
    CHECK(wobble_hz(w, 3) == doctest::Approx(4.25f));
    CHECK(wobble_hz(w, 3) > wobble_hz(w, 2));
    CHECK(wobble_hz(w, 2) > wobble_hz(w, 1));
    // hit 1 gives 10.5 degrees at 0.1 s and -7.5 at 0.3 s... (sin 90 deg at 0.1 s, 2.5 Hz)
    CHECK(wobble_deg(w, 1, 0.1f) == doctest::Approx(12.0f * (1.0f - 0.1f / 0.8f)).epsilon(0.001));
    CHECK(wobble_deg(w, 1, 0.0f) == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(wobble_deg(w, 1, 0.8f) == 0.0f);   // still again at the end of the timer
    CHECK(wobble_deg(w, 1, 5.0f) == 0.0f);
    CHECK(wobble_deg(w, 0, 0.1f) == 0.0f);   // no hit, no wobble
    // the angle never passes the first peak's size and fades: the later peak is lower than the earlier one
    float peak_early = 0, peak_late = 0;
    for (float t = 0; t < 0.4f; t += 0.002f) peak_early = std::fmax(peak_early, std::fabs(wobble_deg(w, 1, t)));
    for (float t = 0.4f; t < 0.8f; t += 0.002f) peak_late = std::fmax(peak_late, std::fabs(wobble_deg(w, 1, t)));
    CHECK(peak_early <= 12.0f);
    CHECK(peak_late < peak_early);
}

TEST_CASE("egg: a hit restarts the wobble clock and the counter runs out with the timer") {
    const Wobble w;
    WobbleClock c;
    CHECK(c.step(w, 0.1f) == 0.0f);   // never hit: still
    c.hit(1);
    CHECK(c.count == 1);
    c.step(w, 0.3f);
    c.hit(2);   // restarted, the counter went up
    CHECK(c.count == 2);
    CHECK(c.since == 0.0f);
    CHECK(c.step(w, 0.05f) != 0.0f);
    c.step(w, 0.9f);   // the timer has run out
    CHECK(c.count == 0);
    c.hit(5);
    CHECK(c.count == 5);
}

TEST_CASE("egg: a player may have the most eggs out and no more") {
    Out o;
    CHECK(o.may_place(1));
    o.add(-7, 0, "Tester");
    CHECK(o.count() == 1);
    CHECK_FALSE(o.may_place(1));
    CHECK(o.may_place(2));
    o.add(-7, 0, "Tester");   // the same egg told twice is one
    CHECK(o.count() == 1);
    CHECK_FALSE(o.may_place(0));   // a limit of 0 places none
    CHECK(o.broke(-7));
    CHECK_FALSE(o.broke(-7));
    CHECK(o.may_place(1));
}

TEST_CASE("egg: an egg the world lost comes back to its placer, one that broke does not") {
    Out o;
    o.add(-1, 0, "Tester");
    o.add(-2, 1, "Tester");
    o.broke(-2);   // broke: told by the server before it went
    std::vector<Out::Egg> back;
    o.prune([](int64_t id) { return id != -1; }, [&](const Out::Egg& e) { back.push_back(e); });
    REQUIRE(back.size() == 1);
    CHECK(back[0].id == -1);
    CHECK(back[0].variant == 0);
    CHECK(back[0].owner == "Tester");
    CHECK(o.count() == 0);
    o.add(-3, 1, "Tester");
    back.clear();
    o.prune([](int64_t) { return true; }, [&](const Out::Egg& e) { back.push_back(e); });   // still there: kept
    CHECK(back.empty());
    CHECK(o.count() == 1);
}

TEST_CASE("egg: the server counts a hit by the hp it took and breaks the egg at the set count") {
    Counter c;
    c.full = 40000.0f;
    CHECK(c.step(40000.0f, 5) == Counter::Step::None);
    CHECK(c.step(39990.0f, 5) == Counter::Step::Hit);
    CHECK(c.hits == 1);
    // the mod heals the egg after a hit: the next tick reads full again
    CHECK(c.step(40000.0f, 5) == Counter::Step::None);
    CHECK(c.step(3.0f, 5) == Counter::Step::Hit);   // a hit of any size is one hit
    CHECK(c.hits == 2);
    c.step(1.0f, 5);
    c.step(1.0f, 5);
    CHECK(c.hits == 4);
    CHECK_FALSE(c.broken);
    CHECK(c.step(39000.0f, 5) == Counter::Step::Break);   // the fifth
    CHECK(c.broken);
    CHECK(c.step(10.0f, 5) == Counter::Step::None);   // nothing more once it broke
    CHECK(c.hits == 5);
    Counter one;
    one.full = 100.0f;
    CHECK(one.step(50.0f, 1) == Counter::Step::Break);   // one hit to break
    Counter unset;   // no full hp read yet: nothing counts
    CHECK(unset.step(0.0f, 5) == Counter::Step::None);
}

TEST_CASE("egg: the book keeps eggs by character and gives them back once") {
    Book b;
    b.add("Tester", 0);
    b.add("Other One", 1);
    b.add("Tester", 1);
    const std::string text = b.text();
    Book again = Book::parse(text);   // the file's round trip
    REQUIRE(again.owed.size() == 3);
    const auto mine = again.take("Tester");
    REQUIRE(mine.size() == 2);
    CHECK(mine[0].variant == 0);
    CHECK(mine[1].variant == 1);
    CHECK(again.owed.size() == 1);
    CHECK(again.owed[0].name == "Other One");
    CHECK(again.take("Tester").empty());   // given once
    // junk lines are skipped, CRLF is read
    Book junk = Book::parse("no tab here\nName\t7\nGood\t1\r\n\n\tbad\n");
    REQUIRE(junk.owed.size() == 1);
    CHECK(junk.owed[0].name == "Good");
    CHECK(junk.owed[0].variant == 1);
}

TEST_CASE("egg: the wire messages, the flakes and the body texts") {
    CHECK(sizeof(PlaceMsg) == 32);
    CHECK(sizeof(EggMsg) == 16);
    CHECK(kChip.count == 6);
    CHECK(kBurst.count == 24);
    CHECK(kBurst.speed > kChip.speed);
    CHECK(palette_of(0).rgb[0][0] > palette_of(1).rgb[0][0]);   // the red egg's colours are redder than the black's
    // the rig turns the shell about its bottom: stage lowers by half the shell's height, the model is raised again inside the turn
    const std::string rig = rig_text("db-egg-red.cub");
    CHECK(rig.find("translate\", 0, 0, -12") != std::string::npos);
    CHECK(rig.find("rot_y\", \"root.rot.y") != std::string::npos);
    CHECK(rig.find("model = \"db-egg-red.cub\"") != std::string::npos);
    CHECK(rig.find("translate\", 0, 0, 12") != std::string::npos);
    CHECK(kHalfHeightVoxels * kBlocksPerVoxel == doctest::Approx(kBox[2] / 2.0f));   // the creature's position is the shell's centre
}

TEST_CASE("egg: the hatch message, the pet item and the clip length") {
    CHECK(sizeof(HatchMsg) == 48);
    const Item red = pet_item_of(0, 160), black = pet_item_of(1, 161);
    CHECK(red.type == 19);
    CHECK(red.sub_type == 160);
    CHECK(black.sub_type == 161);
    CHECK(red.material == 0);
    CHECK(black.material == 1);
    CHECK(red.level == 1);
    CHECK(red.modifier == 0);   // xp 0
    dragon::kinds::Numbers numbers;
    numbers.n[size_t(dragon::kinds::Kind::Pet)] = 160;
    numbers.n[size_t(dragon::kinds::Kind::BlackPet)] = 161;
    numbers.n[size_t(dragon::kinds::Kind::Egg)] = 162;
    CHECK(is_dragon_pet_item(19, 160, numbers));
    CHECK(is_dragon_pet_item(19, 161, numbers));
    CHECK_FALSE(is_dragon_pet_item(19, 162, numbers));
    CHECK_FALSE(is_dragon_pet_item(19, 101, numbers));   // a pet of before the kinds stays the game's
    CHECK_FALSE(is_dragon_pet_item(19, 7, numbers));
    CHECK_FALSE(is_dragon_pet_item(1, 160, numbers));
    CHECK(clip_duration_ms("# hatch\nduration = 5500\nend = \"hold\"\n") == 5500);
    CHECK(clip_duration_ms("end = \"hold\"\n") == 0);
}

TEST_CASE("egg: the last hitter is the one whose threat grew in the tick of the break") {
    // two players hit earlier; in the last tick only 22 grew
    const std::vector<ThreatEntry> before = {{11, 30.0f}, {22, 10.0f}};
    const std::vector<ThreatEntry> now = {{11, 30.0f}, {22, 40.0f}};
    CHECK(last_hitter(before, now) == 22);
    // a new attacker (no entry before) is the one that grew
    const std::vector<ThreatEntry> now2 = {{11, 30.0f}, {22, 10.0f}, {33, 0.5f}};
    CHECK(last_hitter(before, now2) == 33);
    // two grew in one tick: the larger rise wins
    const std::vector<ThreatEntry> now3 = {{11, 31.0f}, {22, 15.0f}};
    CHECK(last_hitter(before, now3) == 22);
    // nothing grew, or no threat at all: nobody
    CHECK(last_hitter(before, before) == 0);
    CHECK(last_hitter({}, {}) == 0);
}

TEST_CASE("egg: who gets the pet: a player's hit, a pet's hit for its owner, else the placer") {
    const std::vector<int64_t> players = {5, 6};
    const std::vector<Owned> pets = {{5, 105}, {6, 106}};
    CHECK(breaker_of(6, players, pets, 5) == 6);     // another player broke it: they get it, not the placer
    CHECK(breaker_of(106, players, pets, 5) == 6);   // a pet's hit counts for its owner
    CHECK(breaker_of(0, players, pets, 5) == 5);     // no hitter: the placer
    CHECK(breaker_of(999, players, pets, 5) == 5);   // a hitter that is neither (a monster): the placer
    CHECK(breaker_of(0, players, pets, 0) == 0);     // nobody at all: the caller falls back to the nearest player
}
