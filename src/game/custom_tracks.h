#pragma once
// Custom tracks (custom_tracks.cpp): a song file's sound as stereo 16-bit samples (custom_tracks_decode.cpp)
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct X86Context;
namespace fn2 {

struct Pcm {
    uint32_t rate = 0;
    std::vector<int16_t> lr;  // left, right, left, ...
    size_t Frames() const { return lr.size() / 2; }
};
// .mp3, .flac or .wav; false with the reason
bool DecodeAudio(const std::filesystem::path& path, Pcm& out, std::string& error);

extern uint32_t custom_tracks;  // 0 the game's songs only, 1 custom songs only, 2 both
void CustomTracksLoad();        // at the start
void CustomTracksRefresh(bool start_server = false, bool leaving = false);  // the songs again as the settings and folders now say, while the
                                                     // game runs; start_server: a server's song started at once after
// the player's own songs (My Corner > CUSTOM TRACKS): their names and whether each is on
struct OwnSong {
    std::string name;
    bool on = true;
};
std::vector<OwnSong> CustomTracksOwn();
void CustomTracksSetOwn(const std::vector<OwnSong>& songs);  // saved, then the songs refreshed
// My Corner > CUSTOM TRACKS (custom_tracks_screen.cpp)
void CustomTracksScreens(uint32_t big, uint32_t size);  // a front end archive just unpacked
void CustomTracksScreenEnter();                         // callGF("FN2_CUSTOMTRAX")
bool CustomTracksScreenName(std::string& title);        // a row's name while the screen loads
void CustomTracksPageTick(X86Context& ctx);             // each front end pad update: the bumpers flip pages of songs

}  // namespace fn2
