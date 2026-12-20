// A server's own tracks: when its owner turns them on (SERVER SETTINGS > SERVER TRACKS; INFO3_R's second flags byte,
// 2), signing in to an account there (ServerTracksSignedIn) downloads its songs into memory, never to the drive
// (http://server:port/tracks/index.txt, a line a song: number, size, modified, file name; then tracks/<number>).
// Custom tracks (custom_tracks.cpp) take those songs first (at once: CustomTracksRefresh), then the player's own, and
// the game's own songs keep the places left. They are dropped when the player leaves the server or the game ends: they
// are for playing on the server, not for keeping (NevEd 2026-12-20).
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using Sock = SOCKET;
static void CloseSock(Sock s) { closesocket(s); }
static bool BadSock(Sock s) { return s == INVALID_SOCKET; }
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using Sock = int;
static void CloseSock(Sock s) { close(s); }
static bool BadSock(Sock s) { return s < 0; }
#endif

#include "app/app.h"
#include "core/log.h"
#include "game/custom_tracks.h"

namespace fn2 {
namespace fs = std::filesystem;
namespace {

std::atomic<bool> g_busy{false};
std::mutex g_note_lock;
std::string g_note;  // what to tell the player when it is done (ServerTracksNote)
std::atomic<bool> g_signed_in{false};  // a server's songs in use: synced and signed in to it this run
std::mutex g_state_lock;
bool g_auth = false;    // signed in to an account on the server connected to
std::string g_host;     // the server connected to with its tracks on: downloaded from once signed in
uint16_t g_port = 0;
bool g_random = false;  // its owner wants its songs in a random order
uint32_t g_seed = 0;    // that order, one per sign-in

// a UTF-8 name as a path
fs::path U8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

// A server's songs are for playing on it, not for keeping (NevEd 2026-12-20): they are downloaded into memory and
// never written to the drive. Custom tracks see them as paths under "fn2mem/<sign-in>/" (ServerTracksFiles) and read
// their bytes from here (ServerTracksBytes). Gone when the player leaves the server; songs already built into the
// game's music are its own copies, so a song playing goes on.
using Bytes = std::shared_ptr<const std::vector<uint8_t>>;
struct MemSong {
    fs::path path;
    Bytes bytes;
};
std::vector<MemSong> g_ready;  // downloaded from the server connected to, waiting for the sign-in (g_state_lock)
std::vector<MemSong> g_songs;  // in use (g_state_lock)
int g_gen = 0;                 // each download's own paths, so custom tracks build changed songs again
const fs::path kMem = "fn2mem";

// the songs dropped from memory; a "server tracks" folder an older version left on the drive deleted
void Wipe() {
    {
        std::lock_guard<std::mutex> hold(g_state_lock);
        g_ready.clear();
        g_songs.clear();
    }
    std::error_code ec;
    const fs::path old = app::ExeDir() / "server tracks";
    if (fs::exists(old, ec)) {
        fs::remove_all(old, ec);
        LOGR("server tracks: the songs an older version kept on the drive deleted");
    }
}

// a GET over plain HTTP (the server's own file port); the body to sink, false on any failure
template <class Sink>
bool Get(const std::string& host, uint16_t port, const std::string& path, Sink&& sink, std::string& error) {
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
        error = "the server's address could not be found";
        return false;
    }
    Sock s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (BadSock(s)) {
        freeaddrinfo(res);
        error = "no socket";
        return false;
    }
#ifdef _WIN32
    DWORD ms = 15000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ms), sizeof ms);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ms), sizeof ms);
#else
    timeval tv{15, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#endif
    const bool connected = connect(s, res->ai_addr, int(res->ai_addrlen)) == 0;
    freeaddrinfo(res);
    if (!connected) {
        CloseSock(s);
        error = "the server's file port did not answer";
        return false;
    }
    const std::string req = "GET " + path + " HTTP/1.0\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
    if (send(s, req.data(), int(req.size()), 0) != int(req.size())) {
        CloseSock(s);
        error = "the request could not be sent";
        return false;
    }
    std::string head;
    char buf[1 << 15];
    bool body = false, ok = true;
    for (;;) {
        const int n = int(recv(s, buf, sizeof buf, 0));
        if (n <= 0) break;
        if (body) {
            if (!sink(buf, size_t(n))) {
                ok = false;
                error = "the song could not be written";
                break;
            }
            continue;
        }
        head.append(buf, size_t(n));
        const size_t end = head.find("\r\n\r\n");
        if (end == std::string::npos) {
            if (head.size() > 16384) {
                ok = false;
                break;
            }
            continue;
        }
        if (head.compare(0, 9, "HTTP/1.1 ") && head.compare(0, 9, "HTTP/1.0 ")) {
            ok = false;
            error = "not an HTTP answer";
            break;
        }
        if (head.compare(9, 3, "200")) {
            ok = false;
            error = "the server answered " + head.substr(9, 3);
            break;
        }
        body = true;
        const std::string rest = head.substr(end + 4);
        if (!rest.empty() && !sink(rest.data(), rest.size())) {
            ok = false;
            break;
        }
    }
    CloseSock(s);
    return ok && body;
}

struct Entry {
    int number = 0;
    uint64_t size = 0;
    int64_t modified = 0;
    std::string name;
};

std::vector<Entry> Parse(const std::string& text) {
    std::vector<Entry> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        Entry e;
        size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1),
               c = b == std::string::npos ? b : line.find('\t', b + 1);
        if (c == std::string::npos) continue;
        e.number = std::atoi(line.substr(0, a).c_str());
        e.size = std::strtoull(line.substr(a + 1, b - a - 1).c_str(), nullptr, 10);
        e.modified = std::strtoll(line.substr(b + 1, c - b - 1).c_str(), nullptr, 10);
        e.name = line.substr(c + 1);
        // a plain file name, a song's extension
        if (e.name.empty() || e.name[0] == '.' || e.name.find_first_of("/\\:*?\"<>|") != std::string::npos) continue;
        const size_t dot = e.name.rfind('.');
        std::string ext = dot == std::string::npos ? std::string() : e.name.substr(dot);
        for (char& ch : ext) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if (ext != ".mp3" && ext != ".flac" && ext != ".wav") continue;
        out.push_back(e);
        if (out.size() >= 64) break;
    }
    return out;
}

void Note(const std::string& text) {
    std::lock_guard<std::mutex> hold(g_note_lock);
    g_note = text;
}

void Activate();

// the server's songs into memory, whole each sign-in
void Sync(std::string host, uint16_t port) {
    std::string index, error;
    if (!Get(host, port, "/tracks/index.txt", [&](const char* d, size_t n) { return index.append(d, n), index.size() < (1 << 20); },
             error)) {
        LOGW("server tracks: the list from %s:%u: %s", host.c_str(), port, error.c_str());
        return;
    }
    const std::vector<Entry> songs = Parse(index);
    int gen;
    {
        std::lock_guard<std::mutex> hold(g_state_lock);
        gen = ++g_gen;
    }
    std::vector<MemSong> got_songs;
    int failed = 0;
    uint64_t total = 0;
    for (const Entry& e : songs) {
        if (e.size > (256u << 20) || total + e.size > (1024ull << 20)) {  // a song over 256 MB, or over 1 GB in all
            LOGW("server tracks: %s: too big to hold in memory", e.name.c_str());
            failed++;
            continue;
        }
        auto bytes = std::make_shared<std::vector<uint8_t>>();
        bytes->reserve(size_t(e.size));
        const bool ok = Get(host, port, "/tracks/" + std::to_string(e.number),
                            [&](const char* d, size_t n) {
                                bytes->insert(bytes->end(), d, d + n);
                                return bytes->size() <= e.size;
                            },
                            error);
        if (!ok || bytes->size() != e.size) {
            LOGW("server tracks: %s: %s", e.name.c_str(), ok ? "cut short" : error.c_str());
            failed++;
            continue;
        }
        total += e.size;
        got_songs.push_back({kMem / std::to_string(gen) / U8(e.name), std::move(bytes)});
    }
    LOGR("server tracks: %zu of %zu song file%s from %s:%u into memory (%.1f MB)", got_songs.size(), songs.size(),
         songs.size() == 1 ? "" : "s", host.c_str(), port, double(total) / (1 << 20));
    if (failed) Note("Some of this server's songs could not be downloaded. They are tried again at the next sign-in.");
    {
        std::lock_guard<std::mutex> hold(g_state_lock);
        if (!g_auth) return;  // left, or connected elsewhere, while it downloaded
        g_ready = std::move(got_songs);
    }
    Activate();
}

// downloaded and signed in: the server's songs in their places now, and one started at once
void Activate() {
    size_t n = 0;
    {
        std::lock_guard<std::mutex> hold(g_state_lock);
        if (!g_auth) return;
        g_songs = std::move(g_ready);
        g_ready.clear();
        n = g_songs.size();
        g_seed = uint32_t(std::chrono::steady_clock::now().time_since_epoch().count()) | 1u;
    }
    g_signed_in = true;
    LOGR("server tracks: signed in: %zu song file%s in use%s", n, n == 1 ? "" : "s", g_random ? ", in a random order" : "");
    CustomTracksRefresh(true);
}

}  // namespace

// menus.cpp, connected to a server: its songs downloaded once signed in (on), or none from it (off)
void ServerTracksSync(const std::string& host, uint16_t port, bool on) {
    {  // a new connection: not signed in there yet
        std::lock_guard<std::mutex> hold(g_state_lock);
        g_auth = false;
        g_ready.clear();
        g_host = on ? host : std::string();
        g_port = on ? port : 0;
    }
    if (!on && g_signed_in.exchange(false)) {
        LOGR("server tracks: %s:%u has its tracks off: the player's own again", host.c_str(), port);
        CustomTracksRefresh(false, true);
        Wipe();
        Note("This server no longer has its own songs. Yours play again.");
    }
}

// menus.cpp: signed in to an account on the server connected to (random: its owner wants its songs shuffled); its
// songs downloaded into memory now, then in play
void ServerTracksSignedIn(bool random) {
    std::string host;
    uint16_t port = 0;
    {
        std::lock_guard<std::mutex> hold(g_state_lock);
        g_auth = true;
        g_random = random;
        host = g_host, port = g_port;
    }
    if (host.empty() || !port || g_busy.exchange(true)) return;
    std::thread([host, port] {
#ifdef _WIN32
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
        Sync(host, port);
#ifdef _WIN32
        WSACleanup();
#endif
        g_busy = false;
    }).detach();
}

// menus.cpp, the server left (LEAVE ... YES): its songs dropped from memory, the player's own (or the game's) again
void ServerTracksLeave() {
    {
        std::lock_guard<std::mutex> hold(g_state_lock);
        g_auth = false;
        g_host.clear(), g_port = 0;
    }
    if (!g_signed_in.exchange(false)) return Wipe();
    LOGR("server tracks: the server left: the player's own songs again");
    // a server's song playing finishes, and its loading loops serve the next fight's loading once at most; then the
    // player's own (or the game's) and their own loops
    CustomTracksRefresh(false, true);
    Wipe();
    Note("The server's songs are off. Your own play again.");
}

// custom_tracks.cpp: the server's songs in a random order (the same one until the next sign-in), with its seed
bool ServerTracksRandom(uint32_t& seed) {
    std::lock_guard<std::mutex> hold(g_state_lock);
    seed = g_seed;
    return g_random;
}

// custom_tracks.cpp, at the start: a folder of songs an older version kept deleted
void ServerTracksStart() { Wipe(); }

// menus.cpp, each tick: a note for the player (once), else empty
std::string ServerTracksNote() {
    std::lock_guard<std::mutex> hold(g_note_lock);
    std::string out;
    out.swap(g_note);
    return out;
}

// custom_tracks.cpp: the songs of the server signed in to, as paths under fn2mem/ (none when not signed in)
std::vector<fs::path> ServerTracksFiles() {
    std::vector<fs::path> out;
    if (!g_signed_in) return out;
    std::lock_guard<std::mutex> hold(g_state_lock);
    for (const MemSong& m : g_songs) out.push_back(m.path);
    return out;
}

// custom_tracks_decode.cpp: a server song's bytes by its fn2mem/ path; null for any other path
std::shared_ptr<const std::vector<uint8_t>> ServerTracksBytes(const fs::path& p) {
    if (p.empty() || *p.begin() != kMem) return nullptr;
    std::lock_guard<std::mutex> hold(g_state_lock);
    for (const MemSong& m : g_songs)
        if (m.path == p) return m.bytes;
    return nullptr;
}

}  // namespace fn2
