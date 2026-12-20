// Custom tracks' files read as stereo 16-bit samples (src/game/custom_tracks.cpp), the same on every platform:
// dr_mp3, dr_flac and dr_wav (src/third_party, public domain or MIT-0, github.com/mackron/dr_libs). dr_mp3 leaves out
// the encoder's delay and padding a LAME Info frame gives, so a loop joins without a gap.
#include <algorithm>
#include <atomic>
#include <thread>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <memory>
#include <vector>

#include "game/custom_tracks.h"

#define DR_MP3_IMPLEMENTATION
#define DR_FLAC_IMPLEMENTATION
#define DR_WAV_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#define DR_FLAC_NO_STDIO
#define DR_WAV_NO_STDIO
#include "third_party/dr_flac.h"
#include "third_party/dr_mp3.h"
#include "third_party/dr_wav.h"

namespace fn2 {
namespace {
// the file in memory (the decoders read from memory: a path with any characters on any platform)
bool ReadFile(const std::filesystem::path& path, std::vector<uint8_t>& bytes) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    bytes.resize(size_t(f.tellg()));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()));
    return bool(f);
}

// interleaved samples of any channel count to left and right (mono to both, more than two: the first two)
void Keep(const int16_t* s, uint64_t frames, uint32_t channels, Pcm& out) {
    out.lr.resize(size_t(frames) * 2);
    for (uint64_t i = 0; i < frames; i++) {
        out.lr[i * 2] = s[i * channels];
        out.lr[i * 2 + 1] = s[i * channels + (channels > 1 ? 1 : 0)];
    }
}
// an mp3 decoded in pieces side by side: a seek table (its points warm the decoder up, the bit reservoir with them),
// then each piece from its own decoder; the same samples as one decoder from the start, about 5 times quicker
bool DecodeMp3(const uint8_t* data, size_t size, Pcm& out, unsigned& channels, unsigned& rate) {
    drmp3 m;
    if (!drmp3_init_memory(&m, data, size, nullptr)) return false;
    channels = m.channels, rate = m.sampleRate;
    drmp3_uint32 count = 256;
    std::vector<drmp3_seek_point> points(count);
    const bool table = drmp3_calculate_seek_points(&m, &count, points.data());
    const drmp3_uint64 total = table ? drmp3_get_pcm_frame_count(&m) : 0;
    drmp3_uninit(&m);
    if (!table || !total || !channels) return false;
    std::vector<int16_t> pcm(size_t(total) * channels);
    const unsigned pieces = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    std::atomic<bool> ok{true};
    std::vector<std::thread> workers;
    for (unsigned k = 0; k < pieces; k++)
        workers.emplace_back([&, k] {
            const drmp3_uint64 from = total * k / pieces, to = total * (k + 1) / pieces;
            drmp3 d;
            if (!drmp3_init_memory(&d, data, size, nullptr)) return void(ok = false);
            drmp3_bind_seek_table(&d, count, points.data());
            if (!drmp3_seek_to_pcm_frame(&d, from) || drmp3_read_pcm_frames_s16(&d, to - from, pcm.data() + from * channels) != to - from)
                ok = false;
            drmp3_uninit(&d);
        });
    for (std::thread& t : workers) t.join();
    if (!ok) return false;
    Keep(pcm.data(), total, channels, out);
    return true;
}
}  // namespace

std::shared_ptr<const std::vector<uint8_t>> ServerTracksBytes(const std::filesystem::path& p);  // server_tracks.cpp

bool DecodeAudio(const std::filesystem::path& path, Pcm& out, std::string& error) {
    std::string ext = path.extension().string();
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    std::vector<uint8_t> own;
    const std::shared_ptr<const std::vector<uint8_t>> mem = ServerTracksBytes(path);  // a server's song, in memory
    if (!mem && !ReadFile(path, own)) return error = mem ? "" : "can't read the file", false;
    const std::vector<uint8_t>& bytes = mem ? *mem : own;
    unsigned channels = 0, rate = 0;
    drmp3_uint64 frames = 0;
    bool ok = false;
    if (ext == ".mp3" && DecodeMp3(bytes.data(), bytes.size(), out, channels, rate)) {
        ok = true;
    } else if (ext == ".mp3") {
        drmp3_config config = {};
        drmp3_int16* s = drmp3_open_memory_and_read_pcm_frames_s16(bytes.data(), bytes.size(), &config, &frames, nullptr);
        channels = config.channels;
        rate = config.sampleRate;
        if ((ok = s && frames && channels)) Keep(s, frames, channels, out);
        drmp3_free(s, nullptr);
    } else if (ext == ".flac") {
        drflac_uint64 n = 0;
        drflac_int16* s = drflac_open_memory_and_read_pcm_frames_s16(bytes.data(), bytes.size(), &channels, &rate, &n, nullptr);
        frames = n;
        if ((ok = s && frames && channels)) Keep(s, frames, channels, out);
        drflac_free(s, nullptr);
    } else if (ext == ".wav") {
        drwav_uint64 n = 0;
        drwav_int16* s = drwav_open_memory_and_read_pcm_frames_s16(bytes.data(), bytes.size(), &channels, &rate, &n, nullptr);
        frames = n;
        if ((ok = s && frames && channels)) Keep(s, frames, channels, out);
        drwav_free(s, nullptr);
    } else {
        return error = "not an .mp3, .flac or .wav", false;
    }
    if (!ok || !rate) return error = "not a sound file that can be read", false;
    out.rate = rate;
    return true;
}

}  // namespace fn2
