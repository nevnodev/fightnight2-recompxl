#pragma once
// Custom tracks (custom_tracks.cpp): a song file's sound as stereo 16-bit samples (custom_tracks_decode.cpp)
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace fn2 {

struct Pcm {
    uint32_t rate = 0;
    std::vector<int16_t> lr;  // left, right, left, ...
    size_t Frames() const { return lr.size() / 2; }
};
// .mp3, .flac or .wav; false with the reason
bool DecodeAudio(const std::filesystem::path& path, Pcm& out, std::string& error);

}  // namespace fn2
