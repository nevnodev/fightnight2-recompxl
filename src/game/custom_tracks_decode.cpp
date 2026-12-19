// Custom tracks' files read as stereo 16-bit samples (src/game/custom_tracks.cpp). Windows: Media Foundation, which
// reads .mp3, .flac and .wav (Windows 10 and later) with nothing added to the build.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "game/custom_tracks.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#endif

namespace fn2 {


namespace {
// An MP3 from LAME (Reaper's export among them) starts with an Info (or Xing) frame that says how many frames follow
// and, in its LAME part, the encoder's delay at the start and padding at the end: what a loop must leave out to join
// without a gap. false when the file has none.
bool LameGapless(const std::filesystem::path& path, uint32_t& frames, uint32_t& delay, uint32_t& padding) {
    std::ifstream f(path, std::ios::binary);
    char head[4096] = {};
    f.read(head, sizeof head);
    const size_t n = size_t(f.gcount());
    const char* begin = head;
    const char* end = head + n;
    const char* const kInfo = "Info"; const char* const kXing = "Xing"; const char* const kLame = "LAME";
    const char* tag = std::search(begin, end, kInfo, kInfo + 4);
    if (tag == end) tag = std::search(begin, end, kXing, kXing + 4);
    const char* lame = std::search(begin, end, kLame, kLame + 4);
    if (tag == end || lame == end || tag + 12 > end || lame + 24 > end) return false;
    auto u8 = [](const char* p) { return uint32_t(uint8_t(*p)); };
    if (!(u8(tag + 7) & 1)) return false;  // no frame count
    frames = u8(tag + 8) << 24 | u8(tag + 9) << 16 | u8(tag + 10) << 8 | u8(tag + 11);
    delay = u8(lame + 21) << 4 | u8(lame + 22) >> 4;
    padding = (u8(lame + 22) & 15) << 8 | u8(lame + 23);
    return frames > 0;
}
}  // namespace

#ifdef _WIN32
namespace {
template <class T>
void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}
}  // namespace

bool DecodeAudio(const std::filesystem::path& path, Pcm& out, std::string& error) {
    static const bool started = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    if (!started) return error = "Media Foundation is not available", false;
    IMFSourceReader* reader = nullptr;
    IMFMediaType* want = nullptr;
    IMFMediaType* got = nullptr;
    bool ok = false;
    do {
        HRESULT hr = MFCreateSourceReaderFromURL(path.wstring().c_str(), nullptr, &reader);
        if (FAILED(hr)) {
            error = "not a sound file Windows can read (" + std::to_string(uint32_t(hr)) + ")";
            break;
        }
        reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        reader->SetStreamSelection(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);
        MFCreateMediaType(&want);
        want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        if (FAILED(reader->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, want))) {
            error = "no 16-bit decoder for it";
            break;
        }
        if (FAILED(reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &got))) break;
        UINT32 channels = 0, rate = 0;
        got->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        got->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        if (!channels || !rate) {
            error = "no channels";
            break;
        }
        out.rate = rate;
        out.lr.clear();
        for (;;) {
            DWORD flags = 0;
            IMFSample* sample = nullptr;
            if (FAILED(reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, nullptr, &sample)))
                break;
            if (sample) {
                IMFMediaBuffer* buf = nullptr;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf))) {
                    BYTE* p = nullptr;
                    DWORD len = 0;
                    if (SUCCEEDED(buf->Lock(&p, nullptr, &len))) {
                        const int16_t* s = reinterpret_cast<const int16_t*>(p);
                        const size_t frames = len / 2 / channels;
                        for (size_t i = 0; i < frames; i++) {
                            out.lr.push_back(s[i * channels]);
                            out.lr.push_back(s[i * channels + (channels > 1 ? 1 : 0)]);
                        }
                        buf->Unlock();
                    }
                    Release(buf);
                }
                Release(sample);
            }
            if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) break;
        }
        ok = !out.lr.empty();
        // Media Foundation's MP3 decoder gives the Info frame's 1152 samples of silence and every frame after it, less
        // 528 samples: the song itself starts 1152 + delay + 1 samples in and runs frames * 1152 - delay - padding
        // (measured on Reaper LAME exports, 2026-12-19: the first sound at 1729 with delay 576)
        uint32_t frames = 0, delay = 0, padding = 0;
        std::string ext = path.extension().string();
        for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ok && ext == ".mp3" && LameGapless(path, frames, delay, padding)) {
            const size_t start = 1152 + size_t(delay) + 1;
            const size_t length = size_t(frames) * 1152 - delay - padding;
            if (start + length <= out.Frames()) {
                out.lr.erase(out.lr.begin() + start * 2 + length * 2, out.lr.end());
                out.lr.erase(out.lr.begin(), out.lr.begin() + start * 2);
            }
        }
    } while (false);
    Release(got);
    Release(want);
    Release(reader);
    return ok;
}
#else
bool DecodeAudio(const std::filesystem::path&, Pcm&, std::string& error) {
    error = "custom tracks are read on Windows only so far";
    return false;
}
#endif

}  // namespace fn2
