// draconix: the boss fight's music. It is not a sound of the world: the track plays on a voice of its own (XAudio2, as the
// Animator does), looped, at the same volume wherever the player is in the fight, and fades in and out. The game's sound engine
// cannot loop or fade, so it is not used. The track is assets/music/boss_theme.ogg (Ogg Vorbis),
// decoded whole to 16-bit PCM when the mod loads (music_decode.cpp, stb_vorbis); a 16-bit PCM WAV is read as well.
//
// The pure part (wanted, Fader, wav_info, decode_track) has no game access and is tested alone; MusicOut is the Windows device.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "brain.hpp"

namespace dragon::music {

constexpr float kRoarMs = 2330.0f;      // the wake-up roar in the sleep_up clip (sound.hpp): the music starts with it
constexpr float kRadius = 90.0f;        // blocks: a player further from the dragon than this is out of the fight
constexpr float kFadeInS = 1.5f;
constexpr float kFadeOutS = 4.0f;
constexpr float kGain = 0.6f;           // the track's volume at the game's sound option of 100

// The distance in blocks between two world positions (65,536 units a block), height left out. The dragon's leap takes it up out
// of sight (about 190 blocks at the hang's end, leap_lift), and the fight does not end there: the music and the health bar keep
// the fight's range on the ground.
inline float horizontal_distance(const int64_t a[3], const int64_t b[3]) {
    const double dx = double(a[0] - b[0]) / 65536.0, dy = double(a[1] - b[1]) / 65536.0;
    return float(std::sqrt(dx * dx + dy * dy));
}

// Whether a dragon in `state` (at `clip_ms` of its clip) calls for the music at a player `distance` blocks away.
inline bool wanted(brain::State state, float clip_ms, float distance) {
    if (distance > kRadius) return false;
    if (state == brain::State::Engaged) return true;
    return state == brain::State::Waking && clip_ms >= kRoarMs;
}

// The music's level, 0 to 1, moving toward 1 while wanted and toward 0 while not.
struct Fader {
    float level = 0.0f;
    void step(bool want, float dt) {
        if (want) level = std::min(1.0f, level + dt / kFadeInS);
        else level = std::max(0.0f, level - dt / kFadeOutS);
    }
    bool silent() const { return level <= 0.0f; }
};

struct WavInfo {
    bool ok = false;
    std::string error;
    size_t fmt_offset = 0, fmt_size = 0, data_offset = 0, data_size = 0;
    uint16_t channels = 0, bits = 0;
    uint32_t rate = 0;
};

// Reads the chunks of a RIFF/WAVE file in memory: 16-bit PCM only.
inline WavInfo wav_info(const std::vector<uint8_t>& b) {
    WavInfo w;
    auto u32 = [&](size_t at) { uint32_t v; std::memcpy(&v, &b[at], 4); return v; };
    auto u16 = [&](size_t at) { uint16_t v; std::memcpy(&v, &b[at], 2); return v; };
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(&b[8], "WAVE", 4) != 0) {
        w.error = "not a WAV file";
        return w;
    }
    for (size_t at = 12; at + 8 <= b.size();) {
        const size_t size = u32(at + 4), body = at + 8;
        if (std::memcmp(&b[at], "fmt ", 4) == 0 && size >= 16 && body + size <= b.size()) {
            w.fmt_offset = body;
            w.fmt_size = size;
            const uint16_t tag = u16(body);
            w.channels = u16(body + 2);
            w.rate = u32(body + 4);
            w.bits = u16(body + 14);
            if (tag != 1 || w.bits != 16 || w.channels < 1 || w.channels > 2) {
                w.error = "not 16-bit PCM of 1 or 2 channels";
                return w;
            }
        } else if (std::memcmp(&b[at], "data", 4) == 0) {
            w.data_offset = body;
            w.data_size = std::min(size, b.size() - body);
            break;
        }
        at = body + size + (size & 1);
    }
    w.ok = w.fmt_size != 0 && w.data_size != 0;
    if (!w.ok) w.error = "no fmt or data chunk";
    return w;
}

// A track as the voice plays it: interleaved 16-bit samples.
struct Track {
    bool ok = false;
    std::string error;
    uint16_t channels = 0;
    uint32_t rate = 0;
    std::vector<int16_t> pcm;
    size_t frames() const { return channels ? pcm.size() / channels : 0; }
};

// Decodes a file in memory: Ogg Vorbis ("OggS") or a 16-bit PCM WAV, 1 or 2 channels (music_decode.cpp).
Track decode_track(const std::vector<uint8_t>& bytes);

// The device: one looping voice, started silent and kept running while the level is above 0, destroyed when it is 0.
class MusicOut {
public:
    MusicOut();
    ~MusicOut();
    MusicOut(const MusicOut&) = delete;
    MusicOut& operator=(const MusicOut&) = delete;
    // Reads the track and opens the device. False and why() when either fails (the mod then goes on silent).
    bool open(const std::string& track_path);
    // The same, on the track's bytes (a zip mod's assets are not on disk): `name` is for the log.
    bool open_memory(const void* data, size_t size, const std::string& name);
    bool ok() const;
    const std::string& why() const { return why_; }
    // Sets the voice's volume (0 to 1 or more); starts the track when it rises from 0 and pauses it at 0 (the place is kept).
    void set_volume(float v);
    void close();

private:
    struct Impl;
    Impl* impl_;
    std::string why_;
};

}  // namespace dragon::music
