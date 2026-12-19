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
//   Song.entrance.mp3   the ring entrance (optional: else the song's first 40 s, faded out)
// .flac and .wav as well. Songs in name order take the places of Fabolous, JaeP, YungWun, CzarNok, PitBull, Juv,
// Shells, GetoBoys and Manhood, in that order (those with two loading loops first).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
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
fs::path ServerTracksFolder();  // server_tracks.cpp: the songs of the server last signed in to with its tracks on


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

// the song's first seconds, faded out at their end: an entrance of the song itself
Pcm Cut(const Pcm& pcm, double seconds, double fade) {
    Pcm out;
    out.rate = pcm.rate;
    const size_t n = std::min(pcm.Frames(), size_t(seconds * pcm.rate)), f = std::min(n, size_t(fade * pcm.rate));
    out.lr.assign(pcm.lr.begin(), pcm.lr.begin() + n * 2);
    for (size_t i = 0; i < f; i++) {
        const float g = float(i) / float(f);
        const size_t at = (n - 1 - i) * 2;
        out.lr[at] = int16_t(out.lr[at] * g);
        out.lr[at + 1] = int16_t(out.lr[at + 1] * g);
    }
    return out;
}

// The disc's entrance cuts (intro.big) carry an arena's reverb in their audio, the full songs (music.big) none: a
// cut matches its song at 0.48-0.55 correlation (0.5 s windows), the direct sound ~26 ms late (2026-12-19, Fabolous
// and Shells). A custom entrance gets the same: an 8-line feedback delay network (Hadamard), 2.5 s to fade 60 dB,
// after a 26 ms pre-delay. Mixed 0.5 dry and 0.8 wet it measured as the disc's (0.50, 0.59), but by ear the direct
// sound was lost: more dry now.
void ArenaReverb(std::vector<int16_t>& lr, uint32_t rate) {
    constexpr double kRt60 = 2.5, kDry = 0.85, kWet = 0.4;  // NevEd 2026-12-19: 0.5/0.8 was too wet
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

std::vector<Song> FindSongs(const fs::path& dir) {
    std::map<std::string, Song> songs;  // by lower-case name: in name order
    std::error_code ec;
    for (const fs::directory_entry& f : fs::directory_iterator(dir, ec)) {
        if (!f.is_regular_file(ec)) continue;
        const std::string ext = Lower(f.path().extension().string());
        if (ext != ".mp3" && ext != ".flac" && ext != ".wav") continue;
        std::string stem = f.path().stem().string(), part;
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
        (part == "load1" ? s.load1 : part == "load2" ? s.load2 : part == "entrance" ? s.entrance : s.full) = f.path();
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

// after the disc is mounted, before the game starts: the songs' files rebuilt in memory
void CustomTracksLoad() {
    const fs::path own = Folder(), server = ServerTracksFolder();
    if (own.empty() && server.empty()) return;
    const fs::path dir = server.empty() ? own : server;  // named in the log
    kernel::Disc* disc = kernel::MountedDiscForChanges();
    if (!disc) {
        LOGW("custom tracks: the game is not a disc image, so custom tracks are off (folder installs come later)");
        return;
    }
    // a server's songs first (its owner's), then the player's own; the game's own keep the places left
    std::vector<Song> songs = server.empty() ? std::vector<Song>() : FindSongs(server);
    if (!server.empty()) LOGR("custom tracks: %zu song%s of the server's from %s", songs.size(), songs.size() == 1 ? "" : "s",
                              server.string().c_str());
    if (!own.empty())
        for (Song& s : FindSongs(own)) {
            bool taken = false;
            for (const Song& t : songs) taken |= Lower(t.name) == Lower(s.name);
            if (!taken) songs.push_back(std::move(s));
        }
    if (songs.empty()) return;
    if (songs.size() > 9) {
        LOGW("custom tracks: %zu songs, the game has places for 9: the first 9 by name are used", songs.size());
        songs.resize(9);
    }
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<uint8_t> music, intro;
    std::vector<BigEntry> music_entries, intro_entries;
    if (!disc->Load(std::string(kMusicDir) + "music.big", music) || !ReadBig(music, music_entries) ||
        !disc->Load(std::string(kMusicDir) + "intro.big", intro) || !ReadBig(intro, intro_entries) ||
        music_entries.size() < 9 || intro_entries.size() < 9) {
        LOGE("custom tracks: the disc's music archives could not be read");
        return;
    }
    auto entry = [](std::vector<BigEntry>& v, const char* name) -> BigEntry* {
        for (BigEntry& e : v)
            if (Lower(e.name) == Lower(name)) return &e;
        return nullptr;
    };
    int used = 0;
    for (size_t i = 0; i < songs.size(); i++) {
        const Song& s = songs[i];
        const Slot& slot = kSlots[kFillOrder[i]];
        Pcm full;
        if (!Decode(s.full, full)) continue;
        BigEntry* m = entry(music_entries, slot.asf);
        BigEntry* in = entry(intro_entries, slot.asf);
        if (!m || !in) continue;
        std::string error;
        auto stream = std::make_shared<std::vector<uint8_t>>();
        const std::vector<uint8_t> orig(music.begin() + m->offset, music.begin() + m->offset + m->size);
        if (!BuildStream(orig, full, *stream, error)) {
            LOGW("custom tracks: %s: %s", s.name.c_str(), error.c_str());
            continue;
        }
        m->bytes = stream;
        // the entrance: its own file, or the song's start
        Pcm ent;
        if (s.entrance.empty() || !Decode(s.entrance, ent)) ent = Cut(full, 40.0, 4.0);
        ArenaReverb(ent.lr, ent.rate);  // as the disc's entrance cuts
        Dump(s.name + ".entrance-built", ent);
        auto entrance = std::make_shared<std::vector<uint8_t>>();
        const std::vector<uint8_t> iorig(intro.begin() + in->offset, intro.begin() + in->offset + in->size);
        if (BuildStream(iorig, ent, *entrance, error)) in->bytes = entrance;
        else LOGW("custom tracks: %s entrance: %s", s.name.c_str(), error.c_str());
        // the loading loops: a song with one loop has it in both of its place's banks
        const fs::path loops[2] = {s.load1.empty() ? s.load2 : s.load1, s.load2.empty() ? s.load1 : s.load2};
        int loops_done = 0;
        for (int b = 0; b < 2; b++) {
            const char* bank = b ? slot.bank2 : slot.bank1;
            Pcm loop;
            if (!bank || loops[b].empty() || !Decode(loops[b], loop)) continue;
            std::vector<uint8_t> borig;
            const std::string path = std::string(kMusicDir) + bank;
            if (!disc->Load(path, borig)) continue;
            auto bytes = std::make_shared<std::vector<uint8_t>>();
            if (!BuildBank(borig, loop, *bytes, error)) {
                LOGW("custom tracks: %s loop %d: %s", s.name.c_str(), b + 1, error.c_str());
                continue;
            }
            // room for the biggest bank beside what the disc's needed (theirs are at most 218 KB)
            g_music_pool = std::max<uint32_t>(g_music_pool, (kMusicPool + uint32_t(bytes->size()) - 0x30000 + 0xFFFF) & ~0xFFFFu);
            if (const char* dump = std::getenv("FN2_CUSTOM_TRACKS_DUMP"); dump && *dump)
                if (std::FILE* f = std::fopen((fs::path(dump) / bank).string().c_str(), "wb")) {
                    std::fwrite(bytes->data(), 1, bytes->size(), f);
                    std::fclose(f);
                }
            if (disc->Replace(path, bytes)) loops_done++;
        }
        // "Artist - Title.mp3" names both; otherwise the name is the title
        Shown& shown = g_shown[kFillOrder[i]];
        const size_t dash = s.name.find(" - ");
        shown.title = Upper(dash == std::string::npos ? s.name : s.name.substr(dash + 3));
        shown.artist = dash == std::string::npos ? std::string() : Upper(s.name.substr(0, dash));
        shown.album = "CUSTOM TRACK";
        LOGR("custom tracks: %s in place of %s (%.0f s at %u Hz, entrance %s, %d loading loop%s)", s.name.c_str(), slot.asf,
             double(full.Frames()) / full.rate, full.rate, s.entrance.empty() ? "from the song" : "its own", loops_done,
             loops_done == 1 ? "" : "s");
        used++;
    }
    if (!used) return;
    if (g_music_pool != kMusicPool) LOGR("custom tracks: music memory %u KB (the game's %u KB) for the loading loops", g_music_pool >> 10, kMusicPool >> 10);
    disc->Replace(std::string(kMusicDir) + "music.big", WriteBig(music, music_entries));
    disc->Replace(std::string(kMusicDir) + "intro.big", WriteBig(intro, intro_entries));
    LOGR("custom tracks: %d song%s from %s ready in %.1f s", used, used == 1 ? "" : "s", dir.string().c_str(),
         std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
}

}  // namespace fn2

// the now-playing box's three lines for a song (0x17EB50, cdecl: song, artist, title, album; each a std::string the
// game's string assign 0x940C0 fills, thiscall: the string, a C string): a custom song's own
X86_EXTERN_FUNC(__imp__sub_0017EB50);
X86_EXTERN_FUNC(__imp__sub_000940C0);
X86_FUNC(sub_0017EB50) {
    const uint32_t song = kernel::R32(ctx.esp + 4);
    const uint32_t out[3] = {kernel::R32(ctx.esp + 8), kernel::R32(ctx.esp + 12), kernel::R32(ctx.esp + 16)};
    __imp__sub_0017EB50(ctx, base);
    if (song >= 9 || fn2::g_shown[song].title.empty()) return;
    static uint32_t text = 0;
    if (!text) text = mem::AllocSystem(3 * 128);
    const fn2::Shown& shown = fn2::g_shown[song];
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
