// draconix: the sounds' cues (src/sound.hpp) against the mod's clips and its assets/sounds/
// folder. No game: nothing is played.
#include "doctest.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "brain.hpp"
#include "pose.hpp"
#include "sound.hpp"

#ifndef DB_MOD_DIR
#error "DB_MOD_DIR must name mods-gameplay/draconix"
#endif

using namespace dragon;

namespace {

std::vector<std::string> cues_in(const char* clip, float prev, float now) {
    std::vector<std::string> out;
    sound::passed(clip, prev, now, [&](const sound::Cue& c) { out.push_back(c.file); });
    return out;
}

// The format tag, channels and bits of a .wav file's fmt chunk; false when the file is not a RIFF WAVE.
bool wav_format(const std::string& path, uint16_t& tag, uint16_t& channels, uint16_t& bits) {
    std::ifstream f(path, std::ios::binary);
    char h[36] = {};
    if (!f.read(h, 36) || std::memcmp(h, "RIFF", 4) != 0 || std::memcmp(h + 8, "WAVEfmt ", 8) != 0) return false;
    std::memcpy(&tag, h + 20, 2);
    std::memcpy(&channels, h + 22, 2);
    std::memcpy(&bits, h + 34, 2);
    return true;
}

}  // namespace

TEST_CASE("sound: a cue is played once, as the clip's time passes it") {
    CHECK(cues_in("bite", -1.0f, 400.0f).empty());
    CHECK(cues_in("bite", 400.0f, 520.0f) == std::vector<std::string>{"db_lunge.wav"});
    CHECK(cues_in("bite", 520.0f, 540.0f).empty());
    CHECK(cues_in("bite", 540.0f, 700.0f).empty());   // the chomp is not on the clip: it plays when a bite lands
    CHECK(cues_in("bite", -1.0f, 1700.0f).size() == 1);
    CHECK(cues_in("idle", -1.0f, 100000.0f).empty());
    CHECK(cues_in("sleep", -1.0f, 100000.0f).empty());
    // a cue at the clip's start is heard when the clip starts at 0, and not by a clip joined after it
    CHECK(cues_in("leap_land", -1.0f, 16.0f) == std::vector<std::string>{"db_lwhoosh.wav"});
    CHECK(cues_in("leap_land", 300.0f, 316.0f).empty());
    CHECK(cues_in("sleep_up", 2300.0f, 2340.0f) == std::vector<std::string>{"db_roar.wav"});
}

TEST_CASE("sound: every cue is inside its clip, and its file is in the mod (or is the game's own)") {
    pose::Poser p;
    REQUIRE(p.load(DB_MOD_DIR, 0.126f));
    std::set<std::string> clips;
    for (const sound::Cue& c : sound::kCues) {
        CAPTURE(c.clip);
        CAPTURE(c.file);
        const float len = p.duration_ms(c.clip);
        CHECK(len > 0.0f);                    // a clip of the body
        CHECK(c.ms >= 0.0f);
        CHECK(c.ms < len);
        CHECK(std::strlen(c.file) <= 127u);
        CHECK(c.volume > 0.0f);
        CHECK(c.pitch >= 0.25f);
        clips.insert(c.clip);
        if (std::strncmp(c.file, "db_", 3) != 0) continue;   // smash1.wav is the game's
        uint16_t tag = 0, channels = 0, bits = 0;
        REQUIRE(wav_format(std::string(DB_MOD_DIR) + "/assets/sounds/" + c.file, tag, channels, bits));
        CHECK(tag == 1);                      // PCM
        CHECK(bits == 16);                    // what the game's engine loads
        CHECK(channels <= 2);
    }
    // the wake-up, the bite, the flame and the leap have sounds; the pet's flight flaps (the climb's too; the landing has none); the idle, sleep and sleep_down none
    CHECK(clips == std::set<std::string>{"sleep_up", "bite", "flame", "leap_jump", "leap_land", "fly", "hover", "climb"});
    for (const char* file : {sound::kHurt, sound::kBiteLanded}) {
        uint16_t tag = 0, channels = 0, bits = 0;
        REQUIRE(wav_format(std::string(DB_MOD_DIR) + "/assets/sounds/" + file, tag, channels, bits));
        CHECK(tag == 1);
        CHECK(bits == 16);
    }
    // the bite's chomp is not a clip's cue (it plays when a bite lands, sound.hpp); the flame's roar of fire is where the fire comes on
    const brain::Params b;
    bool fire = false;
    for (const sound::Cue& c : sound::kCues) {
        CHECK(std::strcmp(c.file, sound::kBiteLanded) != 0);
        if (std::strcmp(c.file, "db_flame.wav") == 0) fire = std::fabs(c.ms - b.flame_on_ms) < 30.0f;
    }
    CHECK(fire);
}

TEST_CASE("sound: quieter with the distance, silent from the range on") {
    CHECK(sound::fade(0.0f) == 1.0f);
    CHECK(sound::fade(0.5f * sound::kRange) == doctest::Approx(0.5f));
    CHECK(sound::fade(sound::kRange) == 0.0f);
    CHECK(sound::fade(3.0f * sound::kRange) == 0.0f);
}
