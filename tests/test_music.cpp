// draconix: the boss music's rules (src/music.hpp) and its track. No device: nothing is played.
#include "doctest.h"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "music.hpp"

#ifndef DB_MOD_DIR
#error "DB_MOD_DIR must name mods-gameplay/draconix"
#endif

using namespace dragon;

TEST_CASE("music: when it is wanted") {
    using brain::State;
    CHECK_FALSE(music::wanted(State::Sleeping, 0.0f, 5.0f));
    CHECK_FALSE(music::wanted(State::Waking, 1000.0f, 5.0f));           // before the roar
    CHECK(music::wanted(State::Waking, music::kRoarMs, 5.0f));          // with the roar
    CHECK(music::wanted(State::Engaged, 0.0f, 50.0f));                  // the same far or near, inside the radius
    CHECK_FALSE(music::wanted(State::Engaged, 0.0f, music::kRadius + 1.0f));
    CHECK_FALSE(music::wanted(State::Returning, 0.0f, 5.0f));           // it gave up
    CHECK_FALSE(music::wanted(State::LyingDown, 0.0f, 5.0f));
}

TEST_CASE("music: the dragon's height in its leap does not count") {
    const int64_t dragon_pos[3] = {0, 0, 190LL * 65536};        // up out of sight, about 190 blocks (leap_lift at the hang's end)
    const int64_t player_pos[3] = {20LL * 65536, 0, 0};         // 20 blocks off on the ground
    const float d = music::horizontal_distance(dragon_pos, player_pos);
    CHECK(d == doctest::Approx(20.0f));
    CHECK(music::wanted(brain::State::Engaged, 0.0f, d));
}

TEST_CASE("music: the fade") {
    music::Fader f;
    CHECK(f.silent());
    f.step(true, music::kFadeInS * 0.5f);
    CHECK(f.level == doctest::Approx(0.5f));
    f.step(true, 10.0f);
    CHECK(f.level == 1.0f);
    f.step(false, music::kFadeOutS * 0.25f);
    CHECK(f.level == doctest::Approx(0.75f));
    f.step(false, 10.0f);
    CHECK(f.silent());
}

TEST_CASE("music: the track is Ogg Vorbis and decodes") {
    std::ifstream in(std::string(DB_MOD_DIR) + "/assets/music/boss_theme.ogg", std::ios::binary);
    REQUIRE(in.good());
    const std::vector<uint8_t> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(b.size() < 8u * 1024 * 1024);   // the 34 MB WAV is what this replaced
    const music::Track t = music::decode_track(b);
    REQUIRE_MESSAGE(t.ok, t.error);
    CHECK(t.channels == 2);
    CHECK(t.rate == 44100);
    CHECK(t.frames() > size_t(t.rate) * 60);   // over a minute
    CHECK_FALSE(music::decode_track(std::vector<uint8_t>(40, 0)).ok);
}

TEST_CASE("music: a 16-bit WAV decodes too") {
    // 44 bytes of header and 4 frames of mono
    std::vector<uint8_t> b = {'R', 'I', 'F', 'F', 44, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0,
                              1, 0, 1, 0, 0x44, 0xAC, 0, 0, 0x88, 0x58, 1, 0, 2, 0, 16, 0, 'd', 'a', 't', 'a', 8, 0, 0, 0,
                              1, 0, 2, 0, 0xFF, 0xFF, 0, 0x80};
    const music::Track t = music::decode_track(b);
    REQUIRE_MESSAGE(t.ok, t.error);
    CHECK(t.channels == 1);
    CHECK(t.rate == 44100);
    REQUIRE(t.frames() == 4);
    CHECK(t.pcm[0] == 1);
    CHECK(t.pcm[2] == -1);
    CHECK(t.pcm[3] == -32768);
    CHECK_FALSE(music::wav_info(std::vector<uint8_t>(40, 0)).ok);
}
