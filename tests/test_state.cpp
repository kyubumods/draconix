// draconix: the state message and what a client plays for it (src/state.hpp). No game.
#include "doctest.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "state.hpp"
#include "tuning.hpp"

using namespace dragon;
using namespace dragon::state;

namespace {

StateMsg msg(brain::Clip clip, uint32_t seq, float clip_ms = 0, move::Gait gait = move::Gait::Stand, int8_t variant = 0) {
    StateMsg s = {};
    s.id = -7;
    s.state = uint8_t(brain::State::Engaged);
    s.clip = uint8_t(clip);
    s.seq = seq;
    s.clip_ms = clip_ms;
    s.gait = uint8_t(gait);
    s.variant = variant;
    s.rate = 1.0f;
    return s;
}

}  // namespace

TEST_CASE("state: the message's layout and its checks") {
    CHECK(sizeof(StateMsg) == 64);
    StateMsg a = msg(brain::Clip::Move, 1);
    CHECK(valid(a));
    StateMsg bad = a;
    bad.clip = brain::kClipKinds;
    CHECK_FALSE(valid(bad));
    bad = a;
    bad.state = 5;
    CHECK_FALSE(valid(bad));
    StateMsg b = a;
    b.clip_ms = 500.0f;
    CHECK_FALSE(changed(a, b));   // the time alone is told at 4 Hz, not at once
    b.target = 1;
    CHECK(changed(a, b));
    b = a;
    b.variant = 1;
    CHECK(changed(a, b));
    b = a;
    b.flags = kMarked;
    CHECK(changed(a, b));
    b = a;
    b.seq = 2;
    CHECK(changed(a, b));
    b = a;
    b.bites = 1;   // a landed bite is told at once, so the clients chomp then
    CHECK(changed(a, b));
}

TEST_CASE("state: a clip of the server side is started once, at the server side's time") {
    uint32_t seen = 0xFFFFFFFFu;
    // a client that meets a dragon in the middle of its wake-up starts there
    Start s = playback(msg(brain::Clip::SleepUp, 1, 1200.0f), seen, "sleep", 300.0f);
    CHECK(s.play);
    CHECK(std::string(s.clip) == "sleep_up");
    CHECK(s.start_ms == 1200.0f);
    CHECK_FALSE(s.loop);
    CHECK(seen == 1);
    // the same state again (the 4 Hz resend): nothing to start
    s = playback(msg(brain::Clip::SleepUp, 1, 1450.0f), seen, "sleep_up", 1450.0f);
    CHECK_FALSE(s.play);
    // the bite, then a second bite: the same clip is started again by the new seq
    s = playback(msg(brain::Clip::Bite, 3, 20.0f), seen, "idle", 900.0f);
    CHECK(s.play);
    CHECK(std::string(s.clip) == "bite");
    CHECK(s.fade_ms == kAttackFadeMs);
    s = playback(msg(brain::Clip::Bite, 5, 0.0f), seen, "bite", 1700.0f);
    CHECK(s.play);
    CHECK(s.start_ms == 0.0f);
    // the fall starts with no blend from the take-off; the sleep loops
    s = playback(msg(brain::Clip::LeapLand, 7), seen, "leap_jump", 2660.0f);
    CHECK(s.play);
    CHECK(s.fade_ms == 0.0f);
    s = playback(msg(brain::Clip::Sleep, 9), seen, "sleep_down", 5000.0f);
    CHECK(s.play);
    CHECK(s.loop);
    CHECK(s.fade_ms == 0.0f);
}

TEST_CASE("state: the walk clips follow the pick, the phase kept within a gait") {
    uint32_t seen = 4;
    // out of an attack into the idle
    Start s = playback(msg(brain::Clip::Move, 5), seen, "bite", 1700.0f);
    CHECK(s.play);
    CHECK(std::string(s.clip) == "idle");
    CHECK(s.loop);
    // out of the wake-up straight into a walk clip
    seen = 4;
    s = playback(msg(brain::Clip::Move, 5, 0, move::Gait::Walk, 1), seen, "sleep_up", 5200.0f);
    CHECK(s.play);
    CHECK(std::string(s.clip) == "walk_left");
    // walking: a turn variant keeps the step's time
    s = playback(msg(brain::Clip::Move, 5, 0, move::Gait::Walk, 0), seen, "walk_left", 640.0f);
    CHECK(s.play);
    CHECK(std::string(s.clip) == "walk");
    CHECK(s.start_ms == 640.0f);
    CHECK(s.fade_ms == move::kVariantFadeMs);
    // the pick it plays already: nothing
    s = playback(msg(brain::Clip::Move, 5, 0, move::Gait::Walk, 0), seen, "walk", 700.0f);
    CHECK_FALSE(s.play);
    // walk to gallop starts the gallop at its start; to a stop, the idle
    s = playback(msg(brain::Clip::Move, 5, 0, move::Gait::Gallop, -1), seen, "walk", 700.0f);
    CHECK(s.play);
    CHECK(std::string(s.clip) == "gallop_right");
    CHECK(s.start_ms == 0.0f);
    s = playback(msg(brain::Clip::Move, 5), seen, "gallop", 300.0f);
    CHECK(s.play);
    CHECK(std::string(s.clip) == "idle");
    s = playback(msg(brain::Clip::Move, 5), seen, "idle", 300.0f);
    CHECK_FALSE(s.play);
}

TEST_CASE("state: the brain's clip names are the body's") {
    CHECK(std::string(brain::clip_name(brain::Clip::Sleep)) == "sleep");
    CHECK(std::string(brain::clip_name(brain::Clip::SleepUp)) == "sleep_up");
    CHECK(std::string(brain::clip_name(brain::Clip::SleepDown)) == "sleep_down");
    CHECK(std::string(brain::clip_name(brain::Clip::Bite)) == "bite");
    CHECK(std::string(brain::clip_name(brain::Clip::Flame)) == "flame");
    CHECK(std::string(brain::clip_name(brain::Clip::LeapJump)) == "leap_jump");
    CHECK(std::string(brain::clip_name(brain::Clip::LeapLand)) == "leap_land");
}

// the black variant
TEST_CASE("black variant: the spawn command's variant, level and wake count") {
    Variant v;
    int level = -1, wake = -1;
    std::string why;
    REQUIRE(parse_spawn("spawn black 12 wake 1", v, level, why, &wake));
    CHECK(v == Variant::Black);
    CHECK(level == 12);
    CHECK(wake == 1);
    REQUIRE(parse_spawn("spawn", v, level, why, &wake));
    CHECK(v == Variant::Red);
    CHECK(wake == 0);   // the tuning's count (3)
    CHECK_FALSE(parse_spawn("spawn black wake", v, level, why, &wake));
    CHECK_FALSE(parse_spawn("spawn black wake 0", v, level, why, &wake));
    CHECK_FALSE(parse_spawn("spawn black wake 256", v, level, why, &wake));
    CHECK(Tuning{}.black_wake_players == 3);
}

TEST_CASE("black variant: x4 hp, x1.3 damage, 15 % hastened, a shorter dodge window, its name") {
    CHECK(kBlackHpMultiplier == doctest::Approx(4.0f * kRedHpMultiplier));
    CHECK(kBlackDamageMultiplier == doctest::Approx(1.3f));
    CHECK(kBlackHaste == doctest::Approx(1.15f));
    CHECK(kBlackAttackSpeed == doctest::Approx(1.15f * 1.15f));
    CHECK(kBlackWindupHaste == doctest::Approx(1.25f));
    CHECK(kBlackRollDodgeMs == kRollDodgeMs * 65 / 100);
    CHECK(std::string(display_name(uint8_t(Variant::Red))) == "Dragon");
    CHECK(std::string(display_name(uint8_t(Variant::Black))) == "Black Dragon");
    CHECK(std::strlen(display_name(uint8_t(Variant::Black))) < 16);   // cube::CreatureData.name is char[16]
}

TEST_CASE("black variant: each red piece has a black one of the same shape") {
    const std::string dir = std::string(DB_MOD_DIR) + "/assets/models/";
    const char* const pieces[] = {"head", "jaw", "chest", "hips", "neck1", "tail5", "wing_l_out", "leg_fr_low"};
    for (const char* piece : pieces) {
        auto slurp = [](const std::string& path) {
            std::string out;
            if (FILE* f = std::fopen(path.c_str(), "rb")) {
                char buf[4096];
                for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) out.append(buf, n);
                std::fclose(f);
            }
            return out;
        };
        const std::string red = slurp(dir + "db-dragon-" + piece + ".cub"), black = slurp(dir + "db-black-dragon-" + piece + ".cub");
        INFO(piece);
        REQUIRE(red.size() > 12);
        REQUIRE(black.size() == red.size());
        CHECK(std::memcmp(red.data(), black.data(), 12) == 0);   // the same size
        size_t filled_red = 0, filled_black = 0, changed = 0;
        for (size_t i = 12; i + 2 < red.size(); i += 3) {
            const bool r = red[i] || red[i + 1] || red[i + 2], b = black[i] || black[i + 1] || black[i + 2];
            filled_red += r, filled_black += b;
            changed += red.compare(i, 3, black, i, 3) != 0;
        }
        CHECK(filled_black == filled_red);   // the same voxels, only recoloured
        CHECK(changed > 0);
    }
}
