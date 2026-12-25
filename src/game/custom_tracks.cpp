// Custom tracks: the player's own songs in place of the game's, everywhere its music plays.
//
// The game has nine licensed songs, each in three places on the disc (AUDIO\MUSIC):
//   music.big   BIGF archive of <Song>.asf, the full songs: the menus' music (0x17EED0 streams one through the AEMS
//               stream player 0x236D24(stream, 500, archive path, entry name))
//   intro.big   the same names, a ~30 s cut each: the ring entrance (0x17F090)
//   <Song>1.bnk and <Song>2.bnk   one looping sound each (BNKl bank, ~5 s): the loading screens' music. 0x16C660
//               picks one of the two at random for the song the menus were playing ([music manager+4], a switch
//               on 0..8; GetoBoys and Manhood have only a 1). The bank is loaded whole into memory.
// Each .asf is an EA SCHl stream: a header block (PT tags: 0x85 sample count, 0x82 channels, 0x84 rate, 0xA0 codec
// 0x0A = EA-XA v2), SCCl (the block count), SCDl blocks (sample count, each channel's offset after the offset table,
// then each channel's EA-XA frames) and SCEl. A bank's sound has the same PT tags plus 0x86/0x87 loop start and end
// and 0x88/0x89 where each channel's frames start (from the BNKl header), 0x26 the first channel's length: a channel's
// frames are whole, one after the other.
//
// A custom song takes one of the nine places (slot): its files are rebuilt in memory with the song encoded in the
// game's own format and served in place of the disc's (kernel::Disc::Replace), so the game plays it as its own: its
// music volume, the EA Trax on/off switches, the loading screens' pick, the entrance's reverb. Full songs go in
// EA-XA's uncompressed frames (0xEE: 28 big-endian samples, as the game's own streams start), so they lose nothing;
// the loading loops, held in memory, go in its 4-bit frames.
//
// The songs are in a folder beside the exe, "custom tracks" (or "custom-tracks", or FN2_CUSTOM_TRACKS):
//   Song.mp3            the full song (menus)
//   Song.load1.mp3      a loading-screen loop; Song.load2.mp3 a second one (optional)
//   Song.entrance.mp3   the ring entrance (optional: else the place's own, the game's entrance music)
// .flac and .wav as well. Songs in name order take the places of Fabolous, JaeP, YungWun, CzarNok, PitBull, Juv,
// Shells, GetoBoys and Manhood, in that order (those with two loading loops first).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>
#include <map>
#include <random>
#include <memory>
#include <string>
#include <vector>

#include "app/app.h"
#include "game/custom_tracks.h"
#include "core/log.h"
#include "kernel/disc.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace fn2 {

namespace fs = std::filesystem;
uint32_t custom_tracks = 2;  // the setting: 0 the game's songs only, 1 custom songs only, 2 the game's and custom
extern const char* const kCustomTracksChoices[];
const char* const kCustomTracksChoices[] = {"Off (the game's own songs)", "Custom songs only", "The game's songs and custom songs", nullptr};
bool level_tracks = true;  // the setting: custom songs brought to the game's songs' loudness (Level)
std::vector<fs::path> ServerTracksFiles();  // server_tracks.cpp: the songs of the server signed in to, in memory (fn2mem/...)
bool ServerTracksRandom(uint32_t& seed);
void ServerTracksStart();  // server_tracks.cpp: a run before's downloaded songs deleted  // server_tracks.cpp: its songs in a random order, the same until the next sign-in  // server_tracks.cpp: the songs of the server last signed in to with its tracks on


namespace {

struct Slot {
    const char* asf;
    const char* bank1;
    const char* bank2;  // null: the game only ever loads bank1 for this song
};
// in the order the game numbers them ([music manager+4], the archives' order)
const Slot kSlots[9] = {
    {"Fabolous.asf", "Fabolou1.bnk", "Fabolou2.bnk"}, {"GetoBoys.asf", "GettoBo1.bnk", nullptr},
    {"JaeP.asf", "JaeP1.bnk", "JaeP2.bnk"},           {"Manhood.asf", "Manhood1.bnk", nullptr},
    {"YungWun.asf", "YungWun1.bnk", "YungWun2.bnk"},  {"CzarNok.asf", "CzarNok1.bnk", "CzarNok2.bnk"},
    {"PitBull.asf", "PitBull1.bnk", "PitBull2.bnk"},  {"Juv.asf", "Juv1.bnk", "Juv2.bnk"},
    {"Shells.asf", "Shells1.bnk", "Shells2.bnk"},
};
// which places custom songs take first: those with two loading loops
const int kFillOrder[9] = {0, 2, 4, 5, 6, 7, 8, 1, 3};

constexpr const char* kMusicDir = "AUDIO\\MUSIC\\";

// the loading loops' banks are loaded into the music memory pool, MEMCLASS_MUSIC: 0x4B000 bytes (0x14A962 gets it
// with 0x230D40(name, size, align) and makes it a heap with 0x230EA0(..., name, memory, size, ...)), room for the
// disc's banks (up to 218 KB) and little more. A longer loop needs a bigger pool: g_music_pool, set once the loops
// are built, before the game makes its pools.
constexpr uint32_t kMusicPool = 0x4B000;
constexpr uint32_t kMusicPoolName = 0x30246C;      // "MEMCLASS_MUSIC"
constexpr uint32_t kMusicHeapName = 0x302464;      // "MUSIC"
uint32_t g_music_pool = kMusicPool;

// what the now-playing box says for a place a custom song took (artist, title, album), upper case as the game's own;
// empty: the game's
struct Shown {
    std::string artist, title, album;
};
Shown g_shown[9];

std::string Upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string Lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// ---- EA-XA v2 ----

const int kCoef[4][2] = {{0, 0}, {240, 0}, {460, -208}, {392, -220}};

int16_t Clamp16(int v) { return int16_t(std::clamp(v, -32768, 32767)); }

// one channel of n samples (stride apart) as EA-XA frames of 28: uncompressed (0xEE frames, 61 bytes) or 4-bit
// (15 bytes, the filter and shift with the least error for each frame)
void EncodeChannel(const int16_t* s, size_t n, size_t stride, bool raw, std::vector<uint8_t>& out) {
    int h1 = 0, h2 = 0;
    int16_t frame[28];
    for (size_t at = 0; at < n; at += 28) {
        for (int i = 0; i < 28; i++) frame[i] = at + i < n ? s[(at + i) * stride] : 0;
        if (raw) {
            out.push_back(0xEE);
            const int16_t hist[2] = {int16_t(h1), int16_t(h2)};
            for (int16_t v : hist) {
                out.push_back(uint8_t(uint16_t(v) >> 8));
                out.push_back(uint8_t(v));
            }
            for (int16_t v : frame) {
                out.push_back(uint8_t(uint16_t(v) >> 8));
                out.push_back(uint8_t(v));
            }
            h1 = frame[27];
            h2 = frame[26];
            continue;
        }
        int best_f = 0, best_sh = 0;
        int64_t best = INT64_MAX;
        uint8_t best_n[28];
        int best_h1 = 0, best_h2 = 0;
        for (int f = 0; f < 4; f++) {
            for (int sh = 0; sh <= 12; sh++) {
                // the decoder (as the game's): ((n << 28) >> (sh + 8) + c1 * h1 + c2 * h2 + 128) >> 8, a nibble
                // weighing 2^(12 - sh). (Until 2026-12-19 this took 2^(20 - sh), the loops 48 dB too quiet in game.)
                const int step = 12 - sh;
                int a = h1, b = h2;
                int64_t err = 0;
                uint8_t nib[28];
                for (int i = 0; i < 28 && err < best; i++) {
                    const int pred_raw = kCoef[f][0] * a + kCoef[f][1] * b;
                    const int r = frame[i] - ((pred_raw + 128) >> 8);
                    int q = (r + (r >= 0 ? (1 << step) / 2 : -((1 << step) / 2))) / (1 << step);
                    q = std::clamp(q, -8, 7);
                    const int v = Clamp16((q * (1 << (20 - sh)) + pred_raw + 128) >> 8);
                    err += int64_t(v - frame[i]) * (v - frame[i]);
                    nib[i] = uint8_t(q & 15);
                    b = a;
                    a = v;
                }
                if (err < best) {
                    best = err;
                    best_f = f;
                    best_sh = sh;
                    std::memcpy(best_n, nib, 28);
                    best_h1 = a;
                    best_h2 = b;
                }
            }
        }
        out.push_back(uint8_t(best_f << 4 | best_sh));
        for (int i = 0; i < 28; i += 2) out.push_back(uint8_t(best_n[i] << 4 | best_n[i + 1]));
        h1 = best_h1;
        h2 = best_h2;
    }
}

void Put32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
    v[at] = uint8_t(x);
    v[at + 1] = uint8_t(x >> 8);
    v[at + 2] = uint8_t(x >> 16);
    v[at + 3] = uint8_t(x >> 24);
}
void Append32(std::vector<uint8_t>& v, uint32_t x) {
    v.resize(v.size() + 4);
    Put32(v, v.size() - 4, x);
}
void PutBE32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
    v[at] = uint8_t(x >> 24);
    v[at + 1] = uint8_t(x >> 16);
    v[at + 2] = uint8_t(x >> 8);
    v[at + 3] = uint8_t(x);
}
uint32_t BE32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// a PT header's tags (from just after "PT", platform, 0) up to 0xFF: where each value is and its length
struct Tag {
    size_t at = 0;
    int len = 0;
};
bool ReadTags(const std::vector<uint8_t>& d, size_t at, std::map<int, Tag>& tags, size_t& end) {
    while (at < d.size()) {
        const int tag = d[at++];
        if (tag == 0xFF) {
            end = at;
            return true;
        }
        if (tag == 0xFC || tag == 0xFD || tag == 0xFE) continue;
        if (at >= d.size()) break;
        const int len = d[at++];
        if (!tags.count(tag)) tags[tag] = {at, len};
        at += len;
    }
    return false;
}
// a tag's value written in its own length: false when it does not fit
bool SetTag(std::vector<uint8_t>& d, const std::map<int, Tag>& tags, int tag, uint32_t value) {
    auto it = tags.find(tag);
    if (it == tags.end() || it->second.len > 4) return false;
    const int len = it->second.len;
    if (len < 4 && value >> (8 * len)) return false;
    for (int i = 0; i < len; i++) d[it->second.at + i] = uint8_t(value >> (8 * (len - 1 - i)));
    return true;
}

// a SCHl stream of the song with the game's own header (the original entry's, its count and rate changed)
bool BuildStream(const std::vector<uint8_t>& original, const Pcm& pcm, std::vector<uint8_t>& out, std::string& error) {
    if (original.size() < 16 || std::memcmp(original.data(), "SCHl", 4) != 0) return error = "no SCHl header", false;
    const uint32_t head = uint32_t(original[4]) | original[5] << 8 | original[6] << 16 | uint32_t(original[7]) << 24;
    if (head > original.size() || std::memcmp(&original[8], "PT", 2) != 0) return error = "no PT header", false;
    out.assign(original.begin(), original.begin() + head);
    std::map<int, Tag> tags;
    size_t end = 0;
    if (!ReadTags(out, 12, tags, end)) return error = "unreadable PT header", false;
    const size_t frames = pcm.Frames();
    if (!SetTag(out, tags, 0x85, uint32_t(frames)) || !SetTag(out, tags, 0x84, pcm.rate) || !SetTag(out, tags, 0x82, 2))
        return error = "the header has no room for this song's length or rate", false;
    // blocks of 86 frames (2408 samples), as the disc's
    constexpr size_t kBlock = 28 * 86;
    const size_t blocks = (frames + kBlock - 1) / kBlock;
    out.insert(out.end(), {'S', 'C', 'C', 'l'});
    Append32(out, 12);
    Append32(out, uint32_t(blocks));
    std::vector<uint8_t> l, r;
    for (size_t at = 0; at < frames; at += kBlock) {
        const size_t n = std::min(kBlock, frames - at);
        l.clear();
        r.clear();
        EncodeChannel(&pcm.lr[at * 2], n, 2, true, l);
        EncodeChannel(&pcm.lr[at * 2 + 1], n, 2, true, r);
        const size_t start = out.size();
        out.insert(out.end(), {'S', 'C', 'D', 'l'});
        Append32(out, 0);
        Append32(out, uint32_t(n));
        Append32(out, 0);
        Append32(out, uint32_t(l.size()));
        out.insert(out.end(), l.begin(), l.end());
        out.insert(out.end(), r.begin(), r.end());
        while ((out.size() - start) & 3) out.push_back(0);
        Put32(out, start + 4, uint32_t(out.size() - start));
    }
    out.insert(out.end(), {'S', 'C', 'E', 'l'});
    Append32(out, 8);
    return true;
}

// a bank with the loop in place of its one sound (the original's header, its tags changed)
bool BuildBank(const std::vector<uint8_t>& original, const Pcm& pcm, std::vector<uint8_t>& out, std::string& error) {
    if (original.size() < 0x20 || std::memcmp(original.data(), "BNKl", 4) != 0) return error = "no BNKl header", false;
    const size_t pt = 0x14 + (uint32_t(original[0x14]) | original[0x15] << 8);
    if (pt + 4 > original.size() || std::memcmp(&original[pt], "PT", 2) != 0) return error = "no PT header", false;
    std::map<int, Tag> tags;
    size_t end = 0;
    if (!ReadTags(original, pt + 4, tags, end) || !tags.count(0x88) || !tags.count(0x89))
        return error = "unreadable PT header", false;
    uint32_t data = 0;
    for (int i = 0; i < tags[0x88].len; i++) data = data << 8 | original[tags[0x88].at + i];
    if (data < end || data > original.size()) return error = "bad data offset", false;
    out.assign(original.begin(), original.begin() + data);
    std::vector<uint8_t> l, r;
    EncodeChannel(pcm.lr.data(), pcm.Frames(), 2, false, l);
    EncodeChannel(pcm.lr.data() + 1, pcm.Frames(), 2, false, r);
    out.insert(out.end(), l.begin(), l.end());
    while (out.size() & 3) out.push_back(0);
    const uint32_t second = uint32_t(out.size());
    out.insert(out.end(), r.begin(), r.end());
    while (out.size() & 3) out.push_back(0);
    const uint32_t frames = uint32_t(pcm.Frames());
    if (!SetTag(out, tags, 0x85, frames) || !SetTag(out, tags, 0x87, frames - 1) || !SetTag(out, tags, 0x84, pcm.rate) ||
        !SetTag(out, tags, 0x89, second) || !SetTag(out, tags, 0x82, 2))
        return error = "the header has no room for this loop's length or rate", false;
    SetTag(out, tags, 0x86, 0);
    SetTag(out, tags, 0x26, second - data);  // the first channel's bytes, as the disc's banks have it
    Put32(out, 8, uint32_t(out.size()));
    return true;
}

// a BIGF archive's entries (big-endian offset, size, name)
struct BigEntry {
    std::string name;
    std::shared_ptr<const std::vector<uint8_t>> bytes;  // replaced, or null: the original's
    uint32_t offset = 0, size = 0;
};
bool ReadBig(const std::vector<uint8_t>& d, std::vector<BigEntry>& entries) {
    if (d.size() < 16 || std::memcmp(d.data(), "BIGF", 4) != 0) return false;
    const uint32_t count = BE32(&d[8]);
    size_t at = 16;
    for (uint32_t i = 0; i < count; i++) {
        if (at + 9 > d.size()) return false;
        BigEntry e;
        e.offset = BE32(&d[at]);
        e.size = BE32(&d[at + 4]);
        at += 8;
        while (at < d.size() && d[at]) e.name += char(d[at++]);
        at++;
        if (uint64_t(e.offset) + e.size > d.size()) return false;
        entries.push_back(std::move(e));
    }
    return true;
}
std::shared_ptr<std::vector<uint8_t>> WriteBig(const std::vector<uint8_t>& original, const std::vector<BigEntry>& entries) {
    auto out = std::make_shared<std::vector<uint8_t>>();
    size_t head = 16;
    for (const BigEntry& e : entries) head += 8 + e.name.size() + 1;
    out->assign(16, 0);
    std::memcpy(out->data(), "BIGF", 4);
    PutBE32(*out, 8, uint32_t(entries.size()));
    PutBE32(*out, 12, uint32_t(head));
    for (const BigEntry& e : entries) {
        out->resize(out->size() + 8);
        out->insert(out->end(), e.name.begin(), e.name.end());
        out->push_back(0);
    }
    size_t at = 16;
    for (const BigEntry& e : entries) {
        out->resize((out->size() + 0xFF) & ~size_t(0xFF));
        const size_t offset = out->size();
        if (e.bytes) out->insert(out->end(), e.bytes->begin(), e.bytes->end());
        else out->insert(out->end(), original.begin() + e.offset, original.begin() + e.offset + e.size);
        PutBE32(*out, at, uint32_t(offset));
        PutBE32(*out, at + 4, uint32_t(out->size() - offset));
        at += 8 + e.name.size() + 1;
    }
    PutBE32(*out, 4, uint32_t(out->size()));
    return out;
}

// The disc's entrance cuts (intro.big) carry an arena's reverb in their audio, the full songs (music.big) none: a
// cut matches its song at 0.48-0.55 correlation (0.5 s windows), the direct sound ~26 ms late (2026-12-19, Fabolous
// and Shells). A custom entrance gets the same: an 8-line feedback delay network (Hadamard), 2.5 s to fade 60 dB,
// after a 26 ms pre-delay. Mixed 0.5 dry and 0.8 wet it measured as the disc's (0.50, 0.59), but by ear the direct
// sound was lost: more dry now.
void ArenaReverb(std::vector<int16_t>& lr, uint32_t rate) {
    // NevEd 2026-12-19: 0.5/0.8 was too wet; 2026-12-20: 0.85 dry still a bit quiet, more dry
    constexpr double kRt60 = 2.5, kDry = 1.0, kWet = 0.4;
    const size_t n = lr.size() / 2;
    const double ms[8] = {29.7, 37.1, 41.1, 43.7, 53.3, 61.9, 71.7, 83.9};
    size_t len[8], pos[8] = {};
    float g[8], lp[8] = {};
    std::vector<float> line[8];
    for (int i = 0; i < 8; i++) {
        len[i] = std::max<size_t>(1, size_t(ms[i] * rate / 1000));
        g[i] = float(std::pow(10.0, -3.0 * double(len[i]) / (kRt60 * rate)));
        line[i].assign(len[i], 0.f);
    }
    const size_t pre = size_t(0.026 * rate);
    std::vector<float> in(n + pre, 0.f);
    for (size_t i = 0; i < n; i++) in[i + pre] = (lr[2 * i] + lr[2 * i + 1]) * 0.5f;
    constexpr float kDamp = 0.05f;  // a one-pole lowpass in each line: the highs fade a little sooner
    for (size_t i = 0; i < n; i++) {
        float y[8], a[8];
        for (int k = 0; k < 8; k++) {
            const float x = line[k][pos[k]];
            lp[k] = x + kDamp * (lp[k] - x);
            y[k] = a[k] = lp[k] * g[k];
        }
        for (int step = 1; step < 8; step <<= 1)
            for (int k = 0; k < 8; k += 2 * step)
                for (int j = k; j < k + step; j++) {
                    const float p = a[j], q = a[j + step];
                    a[j] = p + q;
                    a[j + step] = p - q;
                }
        for (int k = 0; k < 8; k++) {
            line[k][pos[k]] = a[k] * 0.35355339f + in[i] * ((k & 1) ? -0.35f : 0.35f);
            pos[k] = (pos[k] + 1) % len[k];
        }
        const float wl = y[0] - y[2] + y[4] - y[6] + 0.5f * (y[1] + y[5]);
        const float wr = y[1] - y[3] + y[5] - y[7] + 0.5f * (y[2] + y[6]);
        lr[2 * i] = Clamp16(int(std::lround(kDry * lr[2 * i] + kWet * wl)));
        lr[2 * i + 1] = Clamp16(int(std::lround(kDry * lr[2 * i + 1] + kWet * wr)));
    }
}

// ---- loudness ----
// The game's nine songs (music.big) measure -8.9 to -11.7 LUFS (BS.1770 integrated), -10.6 on average, each peaking at
// 0 dBFS (2026-12-20). A custom song is brought to that average (level_tracks): a louder one turned down, a quieter one
// up, its few peaks that would pass -0.3 dBFS held under it by a look-ahead limiter (5 ms ahead, 80 ms back up): the
// game mixes its music with its sounds in its own 16-bit code, so there is no room above full scale to raise a song
// into. Its loading loops get the song's own change, so they keep the level they were made at against it.
constexpr double kStockLufs = -10.6;
constexpr double kStockEntranceLufs = -8.7;  // the disc's entrance cuts (intro.big), reverb and all: louder than the songs

double Lufs(const Pcm& p) {
    if (!p.rate || p.Frames() < p.rate) return -70;
    const double pi = 3.14159265358979, fs_ = p.rate;
    double b[2][3], a[2][2];
    {  // K-weighting: the high shelf, then the high pass (BS.1770, any rate)
        const double G = 3.99984385397, Q = 0.7071752369554193, fc = 1681.9744509555319;
        const double A = std::pow(10, G / 40), w = 2 * pi * fc / fs_, al = std::sin(w) / (2 * Q), c = std::cos(w);
        const double sA = std::sqrt(A), a0 = (A + 1) - (A - 1) * c + 2 * sA * al;
        b[0][0] = A * ((A + 1) + (A - 1) * c + 2 * sA * al) / a0;
        b[0][1] = -2 * A * ((A - 1) + (A + 1) * c) / a0;
        b[0][2] = A * ((A + 1) + (A - 1) * c - 2 * sA * al) / a0;
        a[0][0] = 2 * ((A - 1) - (A + 1) * c) / a0;
        a[0][1] = ((A + 1) - (A - 1) * c - 2 * sA * al) / a0;
        const double f2 = 38.13547087613982, q2 = 0.5003270373253953, w2 = 2 * pi * f2 / fs_;
        const double al2 = std::sin(w2) / (2 * q2), c2 = std::cos(w2), a02 = 1 + al2;
        b[1][0] = 1 / a02, b[1][1] = -2 / a02, b[1][2] = 1 / a02;
        a[1][0] = -2 * c2 / a02, a[1][1] = (1 - al2) / a02;
    }
    const size_t n = p.Frames();
    std::vector<double> sq(n + 1, 0.0), sq1(n + 1, 0.0);
    const auto chan = [&](int ch, std::vector<double>& out) {  // the two channels side by side
        double z[2][2] = {};
        for (size_t i = 0; i < n; i++) {
            double x = p.lr[i * 2 + ch] / 32768.0;
            for (int s = 0; s < 2; s++) {
                const double y = b[s][0] * x + z[s][0];
                z[s][0] = b[s][1] * x - a[s][0] * y + z[s][1];
                z[s][1] = b[s][2] * x - a[s][1] * y;
                x = y;
            }
            out[i + 1] = x * x;
        }
    };
    std::thread right([&] { chan(1, sq1); });
    chan(0, sq);
    right.join();
    for (size_t i = 1; i <= n; i++) sq[i] += sq1[i];
    for (size_t i = 0; i < n; i++) sq[i + 1] += sq[i];
    const size_t blk = size_t(fs_ * 0.4), hop = size_t(fs_ * 0.1);
    std::vector<double> z;
    for (size_t at = 0; at + blk <= n; at += hop) z.push_back((sq[at + blk] - sq[at]) / double(blk));
    auto L = [](double m) { return -0.691 + 10 * std::log10(m + 1e-20); };
    double sum = 0, rel;
    size_t cnt = 0;
    for (double m : z)
        if (L(m) > -70) sum += m, cnt++;
    if (!cnt) return -70;
    rel = L(sum / double(cnt)) - 10;
    sum = 0, cnt = 0;
    for (double m : z)
        if (L(m) > -70 && L(m) > rel) sum += m, cnt++;
    return cnt ? L(sum / double(cnt)) : -70;
}

// the song times 10^(db/20), held under -0.3 dBFS by the limiter
void Level(Pcm& p, double db) {
    const size_t n = p.Frames();
    if (!n || std::fabs(db) < 0.05) return;
    const float gain = float(std::pow(10.0, db / 20)), ceil = 32768.0f * 0.966f;
    const size_t ahead = std::max<size_t>(1, p.rate / 200);
    std::vector<float> need(n);
    for (size_t i = 0; i < n; i++) {
        const float peak = std::max(std::fabs(float(p.lr[2 * i])), std::fabs(float(p.lr[2 * i + 1]))) * gain;
        need[i] = peak > ceil ? ceil / peak : 1.0f;
    }
    // the least of each sample's next "ahead", then averaged over the last "ahead": never above what a peak needs
    std::vector<float> least(n);
    std::vector<size_t> q;  // a deque of indices, values rising
    size_t head = 0;
    for (size_t j = n; j-- > 0;) {
        while (q.size() > head && need[q.back()] >= need[j]) q.pop_back();
        q.push_back(j);
        if (q[head] > j + ahead) head++;
        least[j] = need[q[head]];
        if (head > 4096) q.erase(q.begin(), q.begin() + head), head = 0;
    }
    double run = 0;
    const float up = float(std::pow(10.0, 1.0 / (20.0 * 0.08 * p.rate)));  // back up at 1 dB in 80 ms
    float g = 1;
    for (size_t i = 0; i < n; i++) {
        run += least[i];
        if (i >= ahead) run -= least[i - ahead];
        const float avg = float(run / double(std::min(i + 1, ahead)));
        g = std::min(avg, std::min(1.0f, g * up));
        for (int c = 0; c < 2; c++) {  // rounded half away from zero, as lround (and quicker)
            const float v = p.lr[2 * i + c] * gain * g;
            p.lr[2 * i + c] = Clamp16(int(v + (v >= 0 ? 0.5f : -0.5f)));
        }
    }
}

// the song to a loudness: the change it took (dB), or 0 when it has nothing to measure. The limiter takes a little of
// a raise back, so a raise is tried again with that made up, up to three times
double LevelTo(Pcm& p, double target, double* measured = nullptr) {
    const double lufs = Lufs(p);
    if (measured) *measured = lufs;
    if (lufs <= -60) return 0;
    double db = std::clamp(target - lufs, -12.0, 12.0);
    for (int tries = 0; db > 0 && tries < 2; tries++) {
        Pcm once = p;
        Level(once, db);
        const double short_by = target - Lufs(once);
        if (short_by < 0.2) {  // this try is the one: kept, not levelled again
            p = std::move(once);
            return db;
        }
        db = std::min(db + short_by, 12.0);
    }
    Level(p, db);
    return db;
}

struct Song {
    std::string name;
    fs::path full, load1, load2, entrance;
};

fs::path Folder() {
    if (const char* env = std::getenv("FN2_CUSTOM_TRACKS")) return fs::path(env);
    std::error_code ec;
    for (const char* name : {"custom tracks", "custom-tracks", "custom_tracks"})
        if (fs::is_directory(app::ExeDir() / name, ec)) return app::ExeDir() / name;
    return {};
}

// files into songs: a song's own file and its loops and entrance by name
std::vector<Song> SongsOf(const std::vector<fs::path>& files) {
    std::map<std::string, Song> songs;  // by lower-case name: in name order
    for (const fs::path& path : files) {
        const std::string ext = Lower(path.extension().string());
        if (ext != ".mp3" && ext != ".flac" && ext != ".wav") continue;
        std::string stem = path.stem().string(), part;
        const size_t dot = stem.rfind('.');
        if (dot != std::string::npos) {
            const std::string tail = Lower(stem.substr(dot + 1));
            if (tail == "load1" || tail == "load2" || tail == "entrance") {
                part = tail;
                stem.resize(dot);
            }
        }
        Song& s = songs[Lower(stem)];
        if (s.name.empty()) s.name = stem;
        (part == "load1" ? s.load1 : part == "load2" ? s.load2 : part == "entrance" ? s.entrance : s.full) = path;
    }
    std::vector<Song> out;
    for (auto& [key, s] : songs) {
        if (s.full.empty()) {
            LOGW("custom tracks: %s has loading loops or an entrance but no full song (%s.mp3): left out", s.name.c_str(),
                 s.name.c_str());
            continue;
        }
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<Song> FindSongs(const fs::path& dir) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (const fs::directory_entry& f : fs::directory_iterator(dir, ec))
        if (f.is_regular_file(ec)) files.push_back(f.path());
    return SongsOf(files);
}

// FN2_CUSTOM_TRACKS_DUMP=<folder> (tests): each file as read, a .wav there, to check the reading without the game
void Dump(const fs::path& p, const Pcm& pcm) {
    const char* dir = std::getenv("FN2_CUSTOM_TRACKS_DUMP");
    if (!dir || !*dir) return;
    std::FILE* f = std::fopen((fs::path(dir) / (p.filename().string() + ".wav")).string().c_str(), "wb");
    if (!f) return;
    const uint32_t bytes = uint32_t(pcm.lr.size() * 2);
    const uint32_t head[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746D66, 16, 0x00020001, pcm.rate, pcm.rate * 4,
                               0x00100004, 0x61746164, bytes};
    std::fwrite(head, 4, 11, f);
    std::fwrite(pcm.lr.data(), 2, pcm.lr.size(), f);
    std::fclose(f);
}

bool Decode(const fs::path& p, Pcm& pcm) {
    std::string error;
    if (!DecodeAudio(p, pcm, error) || pcm.Frames() == 0) {
        LOGW("custom tracks: %s could not be read (%s)", p.filename().string().c_str(), error.empty() ? "no sound" : error.c_str());
        return false;
    }
    Dump(p, pcm);
    return true;
}

}  // namespace

namespace {

// ---- the songs in their places, at the start and while the game runs ----
//
// The game reads each archive's table (music.big, intro.big) once, at its start, so the archives are composed
// (kernel::Disc::Compose) with every place at a fixed spot kCap apart, its table entry kCap long: a place's stream is
// then changed on its own (SetPiece) without moving the others. A new stream waits (pending) until the game next starts
// reading that place from its beginning (Watch), so a song or entrance playing goes on to its end as it was; a place
// not playing changes at its next start. The loading loops' banks (read whole when a fight loads: the loop of the song
// last playing) change with the song's place in music.big, so a song playing on keeps its own loops for the fight it
// leads into (NevEd 2026-12-19: still tippin playing on had Fabolous's loop).
// The game's own streams stay on the disc image (pieces read from it), so composing costs no memory.
constexpr uint32_t kHead = 0x1000;      // the table's room
constexpr uint32_t kCap = 0x0E000000;   // a place's room: 224 MB, 17 minutes of a 48 kHz song
constexpr uint32_t kPoolMore = 0xC0000;  // the music memory added when custom songs may load while the game runs

struct Archive {
    const char* file;
    int at_slot[9] = {-1, -1, -1, -1, -1, -1, -1, -1, -1};  // a place's index in the table, by slot
    kernel::DiscPiece stock[9];                              // the game's own stream of each slot
    std::mutex lock;
    std::shared_ptr<const std::vector<uint8_t>> pending[9];  // to put in at that place's next start (null: none)
    bool pending_stock[9] = {};                              // ... or the game's own back
    std::function<void()> then[9];                           // done as it goes in (the banks, the names)
};
Archive g_music{"music.big"}, g_intro{"intro.big"};
std::shared_ptr<const std::vector<uint8_t>> g_stock_bank[9][2];  // the disc's banks, to put back

// what each slot holds now, or is about to (a song's files and their times), so an unchanged one is not built again
struct Built {
    std::string key;  // empty: the game's own
    std::string artist, title;
};
Built g_built[9];
std::mutex g_shown_lock;  // g_shown, read by the now-playing hook on the game's thread

bool g_composed = false;
std::atomic<int> g_start_slot{-1};  // a place to start playing at the menus' next update (CustomTracksStep)
std::mutex g_apply_lock;  // one Apply at a time
std::atomic<int> g_wanted{0}, g_done{0};  // Refresh asks, its thread answers the latest

std::string Path(const char* file) { return std::string(kMusicDir) + file; }

// the archive's table read from the disc, then the archive composed with each place at its fixed spot
bool ComposeArchive(kernel::Disc* disc, Archive& a) {
    uint64_t image = 0;
    uint32_t size = 0;
    if (!disc->ImagePlace(Path(a.file), image, size)) return false;
    const kernel::Disc::Entry* e = disc->Find(Path(a.file));
    std::vector<uint8_t> head(std::min<uint32_t>(size, kHead));
    if (!e || disc->Read(*e, 0, head.data(), uint32_t(head.size())) != head.size()) return false;
    if (head.size() < 16 || std::memcmp(head.data(), "BIGF", 4) != 0) return false;
    const uint32_t count = BE32(&head[8]);
    if (count != 9) return false;
    std::vector<BigEntry> entries;
    size_t at = 16;
    for (uint32_t i = 0; i < count; i++) {
        if (at + 9 > head.size()) return false;
        BigEntry b;
        b.offset = BE32(&head[at]);
        b.size = BE32(&head[at + 4]);
        at += 8;
        while (at < head.size() && head[at]) b.name += char(head[at++]);
        at++;
        if (uint64_t(b.offset) + b.size > size || b.size > kCap) return false;
        entries.push_back(std::move(b));
    }
    // the new table: the same entries, each kCap long at kHead + its index * kCap
    auto table = std::make_shared<std::vector<uint8_t>>(head.begin(), head.begin() + std::min<size_t>(at, kHead));
    std::vector<kernel::DiscPiece> pieces(1 + count);
    size_t t = 16;
    for (uint32_t i = 0; i < count; i++) {
        PutBE32(*table, t, kHead + i * kCap);
        PutBE32(*table, t + 4, kCap);
        t += 8 + entries[i].name.size() + 1;
        for (int k = 0; k < 9; k++)
            if (Lower(entries[i].name) == Lower(kSlots[k].asf)) {
                a.at_slot[k] = int(i);
                a.stock[k] = {kHead + uint64_t(i) * kCap, entries[i].size, nullptr, image + entries[i].offset};
            }
        pieces[1 + i] = {kHead + uint64_t(i) * kCap, entries[i].size, nullptr, image + entries[i].offset};
    }
    for (int k = 0; k < 9; k++)
        if (a.at_slot[k] < 0) return false;
    PutBE32(*table, 4, kHead + count * kCap);
    pieces[0] = {0, uint32_t(table->size()), table, 0};
    if (!disc->Compose(Path(a.file), kHead + count * kCap, std::move(pieces))) return false;
    // a place starting to play takes what waits for it
    Archive* ap = &a;
    disc->Watch(Path(a.file), [ap, disc](uint64_t pos, uint32_t) {
        if (pos < kHead || (pos - kHead) % kCap) return;
        const int index = int((pos - kHead) / kCap);
        for (int k = 0; k < 9; k++) {
            if (ap->at_slot[k] != index) continue;
            std::function<void()> then;
            {
                std::lock_guard<std::mutex> hold(ap->lock);
                if (!ap->pending[k] && !ap->pending_stock[k]) return;
                kernel::DiscPiece piece = ap->stock[k];
                if (ap->pending[k]) piece.size = uint32_t(ap->pending[k]->size()), piece.bytes = ap->pending[k];
                disc->SetPiece(Path(ap->file), size_t(1 + index), piece);
                ap->pending[k].reset();
                ap->pending_stock[k] = false;
                then = std::move(ap->then[k]);
                ap->then[k] = nullptr;
            }
            if (then) then();
            LOGR("custom tracks: %s, %s: the new one in", ap->file, kSlots[k].asf);
            return;
        }
    });
    return true;
}

// A server left (CustomTracksRefresh's leaving): a place's new loading loops go in as its stream next starts, as
// always, or once its present loops have been read whole one more time, whichever comes first. A fight loads the loops
// of the song last playing, so a server's song playing on keeps its own loops for the fight it leads into, and the
// loading after that fight has the player's own (or the game's) (NevEd 2026-12-20: "walk it talk it"'s loop after a
// fight off the server). Swapped a moment after that read, so it is not cut in half.
std::mutex g_after_lock;
std::function<void()> g_after_read[9];  // the slot's banks to put in after their next whole read
std::atomic<bool> g_leaving{false};    // Apply is changing the places for a server left
std::atomic<bool> g_start_first{false};  // Apply starts a server's first song as soon as its place is built

// a read of a place's bank (Watch, before the read): its last piece read, the waiting banks put in shortly after
void BankRead(kernel::Disc* disc, int slot, const char* bank, uint64_t pos, uint32_t len) {
    std::function<void()> swap;
    {
        std::lock_guard<std::mutex> hold(g_after_lock);
        if (!g_after_read[slot]) return;
        const kernel::Disc::Entry* e = disc->Find(Path(bank));
        if (!e || pos + len < e->size) return;
        swap = std::move(g_after_read[slot]);
        g_after_read[slot] = nullptr;
    }
    std::thread([swap = std::move(swap), slot] {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        swap();
        LOGR("custom tracks: %s's loading loops read once more since the server was left: the new ones in", kSlots[slot].asf);
    }).detach();
}

// at the start (nothing playing yet) then is done at once
void Pend(Archive& a, int slot, std::shared_ptr<const std::vector<uint8_t>> bytes, std::function<void()> then = nullptr,
          bool at_start = false) {
    if (&a == &g_music) {
        std::lock_guard<std::mutex> hold(g_after_lock);
        g_after_read[slot] = g_leaving && then && !at_start ? then : nullptr;
        if (then && !at_start)  // as the stream goes in: the banks too, and nothing left waiting for a read
            then = [slot, then] {
                {
                    std::lock_guard<std::mutex> hold(g_after_lock);
                    g_after_read[slot] = nullptr;
                }
                then();
            };
    }
    {
        std::lock_guard<std::mutex> hold(a.lock);
        a.pending[slot] = std::move(bytes);
        a.pending_stock[slot] = !a.pending[slot];
        a.then[slot] = at_start ? nullptr : then;
    }
    if (at_start && then) then();
}

// the player's own songs switched off (My Corner > CUSTOM TRACKS), by lower-case name: "custom tracks off.txt"
fs::path OffFile() { return app::ExeDir() / "custom tracks off.txt"; }
std::vector<std::string> SwitchedOff() {
    std::vector<std::string> out;
    std::ifstream f(OffFile());
    for (std::string line; std::getline(f, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line[0] != '#') out.push_back(Lower(line));
    }
    return out;
}

// the songs wanted, in their order: a server's first, then the player's own; switched-off ones left out
struct Wanted {
    Song song;
    bool server = false;
    bool on = true;
};
std::vector<Wanted> AllSongs() {
    std::vector<Wanted> all;
    const fs::path own = Folder();
    for (Song& s : SongsOf(ServerTracksFiles())) all.push_back({std::move(s), true, true});
    if (uint32_t seed = 0; ServerTracksRandom(seed) && all.size() > 1) {  // its owner's random order (one a sign-in)
        std::mt19937 pick(seed);
        std::shuffle(all.begin(), all.end(), pick);
    }
    if (!own.empty()) {
        // the player's own in an order of this run's (they play only at random, and the places a song takes, the
        // first the menus start on, are by this order): shuffled once a run, the same for every refresh
        std::vector<Song> mine = FindSongs(own);
        static const uint32_t run_seed = uint32_t(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                                         uint32_t(std::random_device{}());
        std::sort(mine.begin(), mine.end(), [](const Song& a, const Song& b) { return Lower(a.name) < Lower(b.name); });
        std::mt19937 pick(run_seed);
        std::shuffle(mine.begin(), mine.end(), pick);
        for (Song& s : mine) {
            bool taken = false;
            for (const Wanted& w : all) taken |= Lower(w.song.name) == Lower(s.name);
            if (!taken) all.push_back({std::move(s), false, true});
        }
    }
    const std::vector<std::string> off = SwitchedOff();
    for (Wanted& w : all)
        w.on = std::find(off.begin(), off.end(), Lower(w.song.name)) == off.end();
    return all;
}

std::string KeyOf(const Song& s) {
    std::string key = level_tracks ? "level|" : "";
    std::error_code ec;
    for (const fs::path* p : {&s.full, &s.load1, &s.load2, &s.entrance}) {
        key += p->string() + "|";
        if (!p->empty()) key += std::to_string(static_cast<long long>(fs::last_write_time(*p, ec).time_since_epoch().count())) + "|";  // libc++: an __int128 count
    }
    return key;
}

// one slot given a song (built now) or the game's own back; false when the song could not be built
bool Fill(kernel::Disc* disc, int slot, const Song* s, bool at_start) {
    const Slot& place = kSlots[slot];
    if (!s) {
        {
            std::lock_guard<std::mutex> hold(g_shown_lock);
            g_shown[slot] = {};
        }
        Pend(g_music, slot, nullptr, [disc, slot] {
            const Slot& place = kSlots[slot];
            for (int b = 0; b < 2; b++)
                if (g_stock_bank[slot][b]) disc->Replace(Path(b ? place.bank2 : place.bank1), g_stock_bank[slot][b]);
        }, at_start);
        Pend(g_intro, slot, nullptr);
        LOGR("custom tracks: %s is the game's own again%s", place.asf, at_start ? "" : " (as its place next starts)");
        return true;
    }
    Pcm full;
    if (!Decode(s->full, full)) return false;
    double level_db = 0;  // the song's change to the game's loudness (level_tracks)
    if (level_tracks) {
        double lufs = 0;
        level_db = LevelTo(full, kStockLufs, &lufs);
        LOGR("custom tracks: %s measured %.1f LUFS: %+.1f dB to the game's %.1f", s->name.c_str(), lufs, level_db, kStockLufs);
        Dump(s->name + ".levelled", full);
    }
    const size_t most = size_t(kCap / 2 / 61 * 28 * 9 / 10);  // the frames a place has room for, with its header
    if (full.Frames() > most) {
        LOGW("custom tracks: %s is longer than a place's %u MB: cut to %.0f s", s->name.c_str(), kCap >> 20,
             double(most) / full.rate);
        full.lr.resize(most * 2);
    }
    std::string error;
    std::vector<uint8_t> orig(g_music.stock[slot].size), iorig(g_intro.stock[slot].size);
    const kernel::Disc::Entry* me = disc->Find(Path(g_music.file));
    const kernel::Disc::Entry* ie = disc->Find(Path(g_intro.file));
    // the game's own header of each (from the image: the composed file's place, the stock piece)
    if (!me || !ie || disc->Read(*me, g_music.stock[slot].at, orig.data(), 0x400) == 0 ||
        disc->Read(*ie, g_intro.stock[slot].at, iorig.data(), 0x400) == 0)
        return false;
    // the entrance built beside the song's stream (it reads the song, unchanged from here)
    auto entrance = std::make_shared<std::vector<uint8_t>>();
    std::thread ent_build([&] {
        Pcm ent;  // only one made for the ring: else the game's own entrance for the place stays
        if (s->entrance.empty() || !Decode(s->entrance, ent)) {
            entrance.reset();
            return;
        }
        ArenaReverb(ent.lr, ent.rate);  // as the disc's entrance cuts
        if (level_tracks) LevelTo(ent, kStockEntranceLufs);  // then to the disc's entrance cuts' loudness
        Dump(s->name + ".entrance-built", ent);
        std::string ent_error;
        if (!BuildStream(iorig, ent, *entrance, ent_error)) {
            LOGW("custom tracks: %s entrance: %s", s->name.c_str(), ent_error.c_str());
            entrance.reset();
        }
    });
    // (the place may hold an earlier custom stream: its header is one of the same shape, as good)
    auto stream = std::make_shared<std::vector<uint8_t>>();
    const bool built = BuildStream(orig, full, *stream, error);
    ent_build.join();
    if (!built) {
        LOGW("custom tracks: %s: %s", s->name.c_str(), error.c_str());
        return false;
    }
    // the loading loops: a song with one loop has it in both of its place's banks
    const fs::path loops[2] = {s->load1.empty() ? s->load2 : s->load1, s->load2.empty() ? s->load1 : s->load2};
    int loops_done = 0;
    std::shared_ptr<const std::vector<uint8_t>> banks[2];
    for (int b = 0; b < 2; b++) {
        const char* bank = b ? place.bank2 : place.bank1;
        if (!bank || !g_stock_bank[slot][b]) continue;
        Pcm loop;
        std::shared_ptr<const std::vector<uint8_t>> use = g_stock_bank[slot][b];
        if (!loops[b].empty() && Decode(loops[b], loop)) {
            Level(loop, level_db);
            auto bytes = std::make_shared<std::vector<uint8_t>>();
            if (!BuildBank(*g_stock_bank[slot][b], loop, *bytes, error)) {
                LOGW("custom tracks: %s loop %d: %s", s->name.c_str(), b + 1, error.c_str());
            } else {
                // the music memory holds the biggest bank beside what the disc's need (theirs are at most 218 KB)
                const uint32_t pool = (kMusicPool + uint32_t(bytes->size()) - 0x30000 + 0xFFFF) & ~0xFFFFu;
                if (at_start) g_music_pool = std::max(g_music_pool, pool);
                if (pool > g_music_pool) {
                    LOGW("custom tracks: %s loop %d needs %u KB of music memory, %u KB were set at the start: the "
                         "game's own loop until the next start", s->name.c_str(), b + 1, pool >> 10, g_music_pool >> 10);
                } else {
                    use = bytes;
                    loops_done++;
                    if (const char* dump = std::getenv("FN2_CUSTOM_TRACKS_DUMP"); dump && *dump)
                        if (std::FILE* f = std::fopen((fs::path(dump) / bank).string().c_str(), "wb")) {
                            std::fwrite(bytes->data(), 1, bytes->size(), f);
                            std::fclose(f);
                        }
                }
            }
        }
        banks[b] = use;
    }
    // "Artist - Title.mp3" names both; otherwise the name is the title
    Shown shown;
    const size_t dash = s->name.find(" - ");
    shown.title = Upper(dash == std::string::npos ? s->name : s->name.substr(dash + 3));
    shown.artist = dash == std::string::npos ? std::string() : Upper(s->name.substr(0, dash));
    shown.album = "CUSTOM TRACK";
    {
        std::lock_guard<std::mutex> hold(g_shown_lock);
        g_shown[slot] = shown;  // the box shows as a song starts: the new names for the new song
    }
    Pend(g_music, slot, stream, [disc, slot, banks0 = banks[0], banks1 = banks[1]] {
        const Slot& place = kSlots[slot];
        if (banks0) disc->Replace(Path(place.bank1), banks0);
        if (banks1) disc->Replace(Path(place.bank2), banks1);
    }, at_start);
    if (entrance) Pend(g_intro, slot, entrance);
    else Pend(g_intro, slot, nullptr);
    LOGR("custom tracks: %s in place of %s (%.0f s at %u Hz, entrance %s, %d loading loop%s)", s->name.c_str(), place.asf,
         double(full.Frames()) / full.rate, full.rate, !entrance ? "the game's" : "its own", loops_done,
         loops_done == 1 ? "" : "s");
    return true;
}

// every slot as the settings and folders now want it; only changed slots are built
void Apply(bool at_start) {
    std::lock_guard<std::mutex> hold(g_apply_lock);
    kernel::Disc* disc = kernel::MountedDiscForChanges();
    if (!disc || !g_composed) return;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<const Song*> use;
    const std::vector<Wanted> all = AllSongs();
    const uint32_t mode = custom_tracks;  // 0 the game's songs, 1 custom songs only, 2 both
    // a server's songs whatever the player's own setting (with the game's when it is off); the player's own by it
    for (const Wanted& w : all)
        if ((w.server || (mode && w.on)) && use.size() < 9) use.push_back(&w.song);
    // custom songs only: they fill every place, over again if fewer than nine
    for (size_t i = 0, n = use.size(); mode == 1 && n && use.size() < 9; i++) use.push_back(use[i % n]);
    std::atomic<int> changed{0}, songs{0};
    const auto one = [&](int i) {
        const int slot = kFillOrder[i];
        const Song* s = i < int(use.size()) ? use[size_t(i)] : nullptr;
        const std::string key = s ? KeyOf(*s) : std::string();
        if (key == g_built[slot].key) {
            songs += s != nullptr;
            return;
        }
        if (Fill(disc, slot, s, at_start)) {
            g_built[slot].key = key;
            songs += s != nullptr;
        } else {
            Fill(disc, slot, nullptr, at_start);
            g_built[slot].key.clear();
        }
        changed++;
    };
    // the first place first: a server's first song started as soon as it is built (g_start_first), not after all nine
    // (about 4 s a song); then the rest side by side, each place its own
    one(0);
    if (g_start_first.exchange(false) && !use.empty() && all.size() && all[0].server) g_start_slot = kFillOrder[0];
    {
        std::atomic<int> next{1};
        std::vector<std::thread> workers;
        // (at the start one at a time: the music memory's size is worked out as they go)
        const unsigned n = at_start ? 1u : std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u);
        for (unsigned w = 0; w < n; w++)
            workers.emplace_back([&] {
                for (int i; (i = next++) < 9;) one(i);
            });
        for (std::thread& t : workers) t.join();
    }
    if (const int c = changed.load(), n = songs.load(); c)
        LOGR("custom tracks: %d custom song%s in place, %d place%s changed in %.1f s", n, n == 1 ? "" : "s", c,
             c == 1 ? "" : "s", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
}

}  // namespace

// after the disc is mounted, before the game starts: the archives composed, the songs put in their places
void CustomTracksLoad() {
    ServerTracksStart();
    kernel::Disc* disc = kernel::MountedDiscForChanges();
    if (!disc) {
        LOGW("custom tracks: the game is not a disc image, so custom tracks are off (folder installs come later)");
        return;
    }
    if (!ComposeArchive(disc, g_music) || !ComposeArchive(disc, g_intro)) {
        LOGE("custom tracks: the disc's music archives could not be read");
        return;
    }
    for (int k = 0; k < 9; k++)
        for (int b = 0; b < 2; b++) {
            const char* bank = b ? kSlots[k].bank2 : kSlots[k].bank1;
            auto bytes = std::make_shared<std::vector<uint8_t>>();
            if (bank && disc->Load(Path(bank), *bytes)) g_stock_bank[k][b] = bytes;
            if (bank) disc->Watch(Path(bank), [disc, k, bank](uint64_t pos, uint32_t len) { BankRead(disc, k, bank, pos, len); });
        }
    g_composed = true;
    // room for loops that come later (a server's, at any sign-in; a song switched on)
    g_music_pool = kMusicPool + kPoolMore;
    Apply(true);
    if (g_music_pool != kMusicPool)
        LOGR("custom tracks: music memory %u KB (the game's %u KB) for the loading loops", g_music_pool >> 10, kMusicPool >> 10);
}

std::vector<OwnSong> CustomTracksOwn() {
    std::vector<OwnSong> out;
    for (const Wanted& w : AllSongs())
        if (!w.server) out.push_back({w.song.name, w.on});
    // listed by name: the songs play in a new order each run, but the screen keeps one
    std::sort(out.begin(), out.end(), [](const OwnSong& a, const OwnSong& b) { return Lower(a.name) < Lower(b.name); });
    return out;
}

void CustomTracksSetOwn(const std::vector<OwnSong>& songs) {
    std::vector<std::string> off;
    for (const std::string& name : SwitchedOff()) {  // songs not listed (beyond the screen's rows) keep theirs
        bool listed = false;
        for (const OwnSong& s : songs) listed |= Lower(s.name) == name;
        if (!listed) off.push_back(name);
    }
    for (const OwnSong& s : songs)
        if (!s.on) off.push_back(Lower(s.name));
    std::ofstream f(OffFile(), std::ios::binary);
    f << "# custom tracks switched off (My Corner > CUSTOM TRACKS), one song a line\n";
    for (const std::string& name : off) f << name << "\n";
    f.close();
    CustomTracksRefresh();
}

// the songs again as the settings and folders now want them (a song switched, a server's songs come or gone), on a
// thread of its own: the latest ask wins
void CustomTracksRefresh(bool start_server, bool leaving) {
    if (!g_composed) return;
    const int ask = ++g_wanted;
    std::thread([ask, start_server, leaving] {
        if (ask != g_wanted.load()) return;  // a newer ask follows
        g_leaving = leaving;
        g_start_first = start_server;  // the first song a server's (Apply's order): its place started (CustomTracksStep)
        Apply(false);
        g_leaving = false;
        g_start_first = false;
        g_done = ask;
    }).detach();
}

// the APT player's update (menu_hover.cpp; the menus only): a place's song started now when asked, the one playing
// cut off. The menus' music manager (0x390C3C): +0 its stream set, +4 the place playing, +0x28 a stop asked, +0x30
// playing; 0x17E5D0 stops it, 0x17F470 starts the place at +4 (as its own update does at a song's end, 0x17F7BD). Not
// while the game holds the music (0x390890, 0x390892), and not when none is playing (the menus' music off)
void CustomTracksStep(X86Context& ctx) {
    const int slot = g_start_slot.exchange(-1);
    if (slot < 0) return;
    const uint32_t m = kernel::R32(0x390C3C);
    if (!m || !kernel::R32(m) || kernel::G<uint8_t>(0x390890) || kernel::G<uint8_t>(0x390892) ||
        kernel::G<uint8_t>(m + 0x28) || !kernel::G<uint8_t>(m + 0x30)) {
        LOGR("custom tracks: a server's song not started now (music %08X: set %08X, place %d, flags %u %u, stop %u, "
             "playing %u)", m, m ? kernel::R32(m) : 0, m ? int(kernel::R32(m + 4)) : -2, kernel::G<uint8_t>(0x390890),
             kernel::G<uint8_t>(0x390892), m ? kernel::G<uint8_t>(m + 0x28) : 0, m ? kernel::G<uint8_t>(m + 0x30) : 0);
        return;
    }
    const uint32_t ecx = ctx.ecx;
    ctx.ecx = m;
    kernel::CallGuest(ctx, 0x17E5D0, {});
    kernel::W32(m + 4, uint32_t(slot));
    kernel::G<uint8_t>(m + 0x31) = 1;
    ctx.ecx = m;
    kernel::CallGuest(ctx, 0x17F470, {});
    ctx.ecx = ecx;
    LOGR("custom tracks: a server's song started at once (its place %d)", slot);
}

}  // namespace fn2

// the now-playing box's three lines for a song (0x17EB50, cdecl: song, artist, title, album; each a std::string the
// game's string assign 0x940C0 fills, thiscall: the string, a C string): a custom song's own
X86_EXTERN_FUNC(__imp__sub_0017EB50);
X86_EXTERN_FUNC(__imp__sub_000940C0);
X86_FUNC(sub_0017EB50) {
    const uint32_t song = kernel::R32(ctx.esp + 4);
    const uint32_t out[3] = {kernel::R32(ctx.esp + 8), kernel::R32(ctx.esp + 12), kernel::R32(ctx.esp + 16)};
    const uint32_t from = kernel::R32(ctx.esp);
    __imp__sub_0017EB50(ctx, base);
    if (song >= 9) return;
    fn2::Shown shown;
    std::string row;
    if (from == 0xC942B) {  // FEA_LoadTrax's rows
        if (!fn2::CustomTracksScreenName(row)) return;  // the game's own EA TRAX: its own songs' names
        shown.title = row;  // My Corner > CUSTOM TRACKS (custom_tracks_screen.cpp): a row's name, no artist
        if (row.empty()) return;
    } else {
        std::lock_guard<std::mutex> hold(fn2::g_shown_lock);
        shown = fn2::g_shown[song];
    }
    if (shown.title.empty()) return;
    static uint32_t text = 0;
    if (!text) text = mem::AllocSystem(3 * 128);
    const std::string* lines[3] = {&shown.artist, &shown.title, &shown.album};
    const uint32_t esp = ctx.esp, ecx = ctx.ecx, eax = ctx.eax;
    for (int i = 0; i < 3; i++) {
        const uint32_t at = text + uint32_t(i) * 128;
        const std::string line = lines[i]->substr(0, 127);
        std::memcpy(kernel::HostPtr(at), line.c_str(), line.size() + 1);
        ctx.esp -= 8;  // as a call: the C string, then a return address the callee's ret 4 takes off
        kernel::W32(ctx.esp + 4, at);
        kernel::W32(ctx.esp, 0x17EBBB);
        ctx.ecx = out[i];
        __imp__sub_000940C0(ctx, base);
        ctx.esp = esp;
    }
    ctx.ecx = ecx;
    ctx.eax = eax;
}

// the menus' next song in order (0x17E6F0; 0x17E610 picks at random): custom tracks play only at random, as their
// places are the game's songs' and its order theirs
X86_EXTERN_FUNC(__imp__sub_0017E6F0);
X86_EXTERN_FUNC(__imp__sub_0017E610);
X86_FUNC(sub_0017E6F0) {
    if (fn2::custom_tracks) __imp__sub_0017E610(ctx, base);
    else __imp__sub_0017E6F0(ctx, base);
}

// the menus' music started on the place at the manager's +4 (0x17F470, thiscall): the first start of a run is on place
// 0 (the manager is made with +4 0), so with custom tracks on a place is picked at random first, as later ones are
X86_EXTERN_FUNC(__imp__sub_0017F470);
X86_FUNC(sub_0017F470) {
    static bool started = false;
    if (!started && fn2::custom_tracks) {
        // (the game's own random pick, 0x17E610, starts from the same seed each run): one of the places switched on
        // (the profile's EA TRAX bits, 0x1659B0 +0x24 bit 3 + place), by the host's randomness
        const uint32_t ecx = ctx.ecx, eax = ctx.eax;
        const uint32_t bits = kernel::R32(kernel::CallGuest(ctx, 0x1659B0, {}) + 0x24);
        ctx.ecx = ecx, ctx.eax = eax;
        int on[9], n = 0;
        for (int i = 0; i < 9; i++)
            if (bits >> (3 + i) & 1) on[n++] = i;
        if (n) kernel::W32(ecx + 4, uint32_t(on[std::random_device{}() % uint32_t(n)]));
        LOGR("custom tracks: the menus' music starts on place %d", int(kernel::R32(ecx + 4)));
    }
    started = true;
    __imp__sub_0017F470(ctx, base);
}

// the music pool's size, made bigger for long loading loops (above)
X86_EXTERN_FUNC(__imp__sub_00230D40);
X86_FUNC(sub_00230D40) {
    if (kernel::R32(ctx.esp + 4) == fn2::kMusicPoolName && kernel::R32(ctx.esp + 8) == fn2::kMusicPool)
        kernel::W32(ctx.esp + 8, fn2::g_music_pool);
    __imp__sub_00230D40(ctx, base);
}
X86_EXTERN_FUNC(__imp__sub_00230EA0);
X86_FUNC(sub_00230EA0) {
    if (kernel::R32(ctx.esp + 8) == fn2::kMusicHeapName && kernel::R32(ctx.esp + 16) == fn2::kMusicPool)
        kernel::W32(ctx.esp + 16, fn2::g_music_pool);
    __imp__sub_00230EA0(ctx, base);
}
