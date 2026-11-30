// draconix: decode_track (music.hpp). Ogg Vorbis goes through stb_vorbis (third_party/stb_vorbis, public domain or MIT),
// compiled here alone so the mod and its tests share it; a WAV is copied out of its data chunk.
#include "music.hpp"

#include <cstdlib>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace dragon::music {

Track decode_track(const std::vector<uint8_t>& b) {
    Track t;
    if (b.size() >= 4 && std::memcmp(b.data(), "OggS", 4) == 0) {
        int channels = 0, rate = 0;
        short* out = nullptr;
        const int frames = stb_vorbis_decode_memory(b.data(), int(b.size()), &channels, &rate, &out);
        if (frames <= 0 || !out) {
            t.error = "not a readable Ogg Vorbis file";
            std::free(out);
            return t;
        }
        if (channels < 1 || channels > 2) {
            t.error = "not 1 or 2 channels";
            std::free(out);
            return t;
        }
        t.channels = uint16_t(channels);
        t.rate = uint32_t(rate);
        t.pcm.assign(out, out + size_t(frames) * size_t(channels));
        std::free(out);
        t.ok = true;
        return t;
    }
    const WavInfo w = wav_info(b);
    if (!w.ok) {
        t.error = w.error == "not a WAV file" ? "neither Ogg Vorbis nor WAV" : w.error;
        return t;
    }
    t.channels = w.channels;
    t.rate = w.rate;
    t.pcm.resize(w.data_size / 2);
    std::memcpy(t.pcm.data(), b.data() + w.data_offset, t.pcm.size() * 2);
    t.ok = true;
    return t;
}

}  // namespace dragon::music
