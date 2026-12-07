// draconix: the music's XAudio2 voice (music.hpp). xaudio2_9.dll, else xaudio2_8.dll, is loaded from System32, as the Animator
// does, so a PC with neither only loses the music.
#include "music.hpp"

#include <windows.h>
#include <xaudio2.h>

#include <cstdio>
#include <fstream>

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

namespace dragon::music {

namespace {
using CreateFn = HRESULT(WINAPI*)(IXAudio2**, UINT32, UINT32);
constexpr UINT32 kProcessor1 = 0x1;   // XAUDIO2_DEFAULT_PROCESSOR of 2.8 and 2.9

std::string hex(HRESULT hr) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%08lX", static_cast<unsigned long>(hr));
    return b;
}
}  // namespace

struct MusicOut::Impl {
    HMODULE dll = nullptr;
    IXAudio2* xa = nullptr;
    IXAudio2MasteringVoice* master = nullptr;
    IXAudio2SourceVoice* voice = nullptr;
    Track track;
    bool running = false;
};

MusicOut::MusicOut() : impl_(new Impl), why_("not opened") {}
MusicOut::~MusicOut() {
    close();
    delete impl_;
}

bool MusicOut::ok() const { return impl_->voice != nullptr; }

bool MusicOut::open(const std::string& path) {
    close();
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        why_ = "cannot read " + path;
        return false;
    }
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return open_memory(bytes.data(), bytes.size(), path);
}

bool MusicOut::open_memory(const void* data, size_t size, const std::string& name) {
    close();
    const std::vector<uint8_t> bytes(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    impl_->track = decode_track(bytes);
    if (!impl_->track.ok) {
        why_ = name + ": " + impl_->track.error;
        return false;
    }
    const Track& t = impl_->track;
    WAVEFORMATEX fmt = {};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = t.channels;
    fmt.nSamplesPerSec = t.rate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = WORD(t.channels * 2);
    fmt.nAvgBytesPerSec = t.rate * fmt.nBlockAlign;
    // The thread this runs on has no COM yet (0x800401F0 from CreateMasteringVoice): join its apartment, or the game's if it has one.
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const wchar_t* dlls[] = {L"xaudio2_9.dll", L"xaudio2_8.dll"};
    why_ = "neither xaudio2_9.dll nor xaudio2_8.dll is in System32";
    for (const wchar_t* name : dlls) {
        HMODULE m = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) continue;
        auto create = reinterpret_cast<CreateFn>(reinterpret_cast<void*>(GetProcAddress(m, "XAudio2Create")));
        IXAudio2* xa = nullptr;
        HRESULT hr = create ? create(&xa, 0, kProcessor1) : E_NOINTERFACE;
        if (FAILED(hr) || !xa) {
            why_ = "XAudio2Create failed (" + hex(hr) + ")";
            FreeLibrary(m);
            continue;
        }
        IXAudio2MasteringVoice* mv = nullptr;
        hr = xa->CreateMasteringVoice(&mv);
        if (FAILED(hr) || !mv) {
            why_ = "no sound output device (" + hex(hr) + ")";
            xa->Release();
            FreeLibrary(m);
            return false;
        }
        IXAudio2SourceVoice* v = nullptr;
        hr = xa->CreateSourceVoice(&v, &fmt, 0, 1.0f);
        if (FAILED(hr) || !v) {
            why_ = "the device refused the track's format (" + hex(hr) + ")";
            mv->DestroyVoice();
            xa->Release();
            FreeLibrary(m);
            return false;
        }
        v->SetVolume(0.0f);
        impl_->dll = m;
        impl_->xa = xa;
        impl_->master = mv;
        impl_->voice = v;
        why_.clear();
        return true;
    }
    return false;
}

void MusicOut::set_volume(float vol) {
    Impl& s = *impl_;
    if (!s.voice) return;
    if (vol <= 0.0f) {
        if (s.running) {   // silent: stop, and start the track over at the next fight
            s.voice->Stop(0);
            s.voice->FlushSourceBuffers();
            s.running = false;
        }
        return;
    }
    if (!s.running) {
        XAUDIO2_BUFFER buf = {};
        buf.AudioBytes = static_cast<UINT32>(s.track.pcm.size() * 2);
        buf.pAudioData = reinterpret_cast<const BYTE*>(s.track.pcm.data());
        buf.LoopCount = XAUDIO2_LOOP_INFINITE;
        if (FAILED(s.voice->SubmitSourceBuffer(&buf)) || FAILED(s.voice->Start(0))) return;
        s.running = true;
    }
    s.voice->SetVolume(vol);
}

void MusicOut::close() {
    Impl& s = *impl_;
    if (s.voice) s.voice->DestroyVoice();
    if (s.master) s.master->DestroyVoice();
    if (s.xa) s.xa->Release();
    if (s.dll) FreeLibrary(s.dll);
    s = Impl();
}

}  // namespace dragon::music
