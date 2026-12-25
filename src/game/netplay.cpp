// LAN play, first prototype (FN2_NET=local_port:peer_ip:peer_port, FN2_NET_SIDE=0 or 1, FN2_NET_DELAY=frames):
// two copies of the game run in lockstep, as the US release's online fights did. Every frame each side's controller
// is shared, and both games see the same two controllers: side 0's on port 0, side 1's on port 1, as one console
// with two controllers. A frame is the game's pad update: 0x935A0 in the menus, 0x231940 (EA's pad library's copy,
// called through a pointer) in a fight; each reads the four ports. A frame waits until the other side's input for
// it has come. Local input is used FN2_NET_DELAY frames later (default 3), so network delay does not stall the game.
// Loads: the menus keep polling the pads while a fight loads, as many times as the load takes, so the two sides
// leave the menus at different frame counts. Each switch between the two pad updates starts a new epoch, whose
// frames count from 1 again on both sides: frames of an epoch the other side has already left get no input from it
// (nothing pressed), since only a load is running then.
// The random streams are seeded from the clock at boot (0x169720, the low word of a FILETIME through 0x247A79); in a
// net game both sides seed them with one value. Each frame carries a hash of the game's state after the frame before
// (the random streams, the twister, game time, the pad table); a mismatch is logged ("net: desync").
// Pad reads that are not frames (0xCD910's, during loads) see both controllers empty and are undone afterwards.
// FN2_NET_TRACE=1 logs that state's parts each time it changes, to find what parted.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <memory>
#if defined(XBE_SDL_HOST) && !defined(_WIN32)
#include <SDL3/SDL.h>
#endif
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
// macOS and Linux: BSD sockets under the Winsock names this file uses
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <thread>
namespace {
using SOCKET = int;
using u_long = unsigned long;
constexpr SOCKET INVALID_SOCKET = -1;
inline int closesocket(SOCKET s) { return close(s); }
inline int WSAGetLastError() { return errno; }
struct WSADATA {};
inline int WSAStartup(int, WSADATA*) { return 0; }
inline int MAKEWORD(int a, int b) { return a | b << 8; }
// FIONBIO only: non-blocking on or off
inline int ioctlsocket(SOCKET s, long, const unsigned long* on) {
    int flags = fcntl(s, F_GETFL, 0);
    return fcntl(s, F_SETFL, *on ? flags | O_NONBLOCK : flags & ~O_NONBLOCK);
}
inline void Sleep(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
inline unsigned long GetCurrentThreadId() {
    uint64_t id = 0;
    pthread_threadid_np(nullptr, &id);
    return (unsigned long)id;
}
}  // namespace
#ifndef FIONBIO
#define FIONBIO 0
#endif
#endif

#include "crypto.h"

#include <algorithm>
#include <array>
#include <vector>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include <filesystem>
#include <fstream>

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace fn2 {
void LanMenuLinked();  // menus.cpp
bool OnlineSessionOver();  // menus.cpp: true: back to the server's lobby
void LanRulesLeave();      // lan_rules.cpp: the host's rules screen left for the title
namespace voice {          // voice.cpp: voice chat on the session's path
void Start();
bool TakeOutgoing(std::vector<uint8_t>& p);
bool IsVoice(const void* p, int n);
void Incoming(const void* p, int n);
}
std::string Screen();  // screens.cpp
void LanRulesOut(int8_t* out);  // lan_rules.cpp
void LanRulesIn(const int8_t* in);
void LanRulesApply(X86Context& ctx);
void LanRulesTick(X86Context& ctx);
void LanRulesStart(X86Context& ctx);
void ClassicLoadingOverride(int seconds);  // classic_loading.cpp: a server's hold, -1 the player's own
}
extern void Speak(const char* utf8);  // access.cpp

namespace fn2::net {
namespace {

struct In {  // one controller for one frame
    uint16_t buttons = 0;
    uint8_t analog[8] = {};
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
};
static_assert(sizeof(In) == 18);

constexpr uint32_t kMagic = 0x4E324650;
// the random state handed over as each epoch begins: the four streams, the twister's index and next word
// and the task runner's pass count (0x37FE34, 0x14C920's; its parity picks work in 0x126C40), which the load leaves
// apart by a pass or so; and the clock's two tick counts (0x39D270, 0x39D274: equal on both sides once in step, apart
// when a session starts from the menus)
constexpr uint32_t kRngAt[] = {0x351FB4, 0x351FB8, 0x351FBC, 0x351FC0, 0x353BC0, 0x395E9C, 0x37FE34, 0x39D270, 0x39D274};
constexpr int kRng = 9;
constexpr uint32_t kTicksPerFrame = 2;
constexpr int kResend = 8;  // each packet carries the last frames again
struct Packet {
    uint32_t magic;
    uint32_t epoch;
    uint32_t frame;        // the newest frame of ours inside
    uint32_t prev_closed;  // the last frame of our epoch before this one
    uint32_t hash_frame;   // a frame of this epoch and the hash of the state it started from
    uint32_t hash;
    uint32_t rng[kRng];  // side 0: its random state as this epoch began
    uint32_t epoch_delay;  // side 0: the input delay of this epoch, from the round trip time
    uint32_t sent_ms;      // the sender's clock, and the last of ours it had and how long ago: the round trip
    uint32_t echo_ms;
    uint32_t echo_age;
    uint32_t resync_want;  // side 1: the number of the resync it wants (it found this epoch parted), 0: none
    uint32_t resync_epoch, resync_frame;  // side 0: both copy its memory at the start of that frame
    In in[kResend];      // frame - kResend + 1 .. frame
    struct Shared {      // side 0: the last values both sides use where the game reads a clock (Agree)
        uint32_t epoch, frame, index, value;
    } shared[4];
};

uint64_t Key(uint32_t epoch, uint32_t frame) { return uint64_t(epoch) << 32 | frame; }

struct State {
    bool on = false;
    bool lan = false;      // a session started from the title menu (LAN PLAY): epoch 1 hands over the state too
    bool lan_enter = false;  // its first frame: both sides leave the popup for Play Now's controller select
    bool fight = false;      // this epoch is a fight (game time running)
    bool lan_hold = false;   // our controller held since the session began: not yet ours to send
    bool screen_edge = false;  // a menu screen came up (FeInitScreen) since the last frame
    // the host backed out to its rules screen: the session plays on until the joiner reaches the title and goes quiet
    // (half a second), or three seconds pass, then ends for the host too
    bool ending = false;
    std::chrono::steady_clock::time_point ending_at;
    // the last new press by each side's controller (the screen reader stays quiet about the other player's menu moves)
    std::chrono::steady_clock::time_point pressed[2];
    std::chrono::steady_clock::time_point heard;  // the other side's last packet (a LAN session ends after 10 s of silence)
    int side = 0;
    int delay = 3;
    SOCKET sock = INVALID_SOCKET;
    sockaddr_in peer{};
    uint32_t epoch = 1, frame = 0;  // frames stepped in this epoch
    uint32_t prev_closed = 0;
    int poller = 0;                 // which pad update the last frame was (1 menus, 2 fight)
    std::map<uint32_t, In> mine;    // this epoch
    std::map<uint64_t, In> theirs;
    std::map<uint64_t, uint32_t> my_hash, their_hash;
    uint32_t their_epoch = 0, their_newest = 0;
    std::map<uint32_t, uint32_t> their_closed;  // epoch -> its last frame, once they left it
    In cur[2];                                  // this frame's two controllers
    uint64_t waited_ms = 0;
    uint32_t frames_total = 0;
    bool desynced = false;          // in this epoch
    uint32_t desync_epoch = 0;      // the last epoch a desync was reported in
    uint32_t my_rng[kRng] = {};
    uint32_t my_epoch_delay = 0;
    std::map<uint32_t, uint32_t> their_delay;  // epoch -> side 0's delay for it
    uint32_t echo_ms = 0;                      // the newest sent_ms of theirs, and when it came
    std::chrono::steady_clock::time_point echo_at{};
    std::deque<uint32_t> rtt;                  // the last 200 round trips, in ms
    std::map<uint32_t, std::array<uint32_t, kRng>> their_rng;  // epoch -> side 0's state as it began
    SOCKET listen_sock = INVALID_SOCKET;     // side 0: TCP on the same port, for a resync's pages
    uint32_t resync_want = 0;                // side 1: the number of the resync it asks for
    uint32_t resync_epoch = 0, resync_frame = 0;  // the agreed one, 0: none
    uint32_t resyncs = 0;
    std::deque<Packet::Shared> shared_out;               // side 0: the last agreed values, sent again and again
    std::map<std::array<uint32_t, 3>, uint32_t> shared_in;  // side 1: (epoch, frame, index) -> side 0's value
    uint32_t shared_frame = 0, shared_index = 0;          // this frame's count of them
    // FN2_NET_RESYNC=1: mend a desync by copying side 0's memory, less what differs while in step (learnt by a
    // survey every minute). Experimental and off: the streaming thread still crashed after one (see PROGRESS.md)
    bool resync_on = false;
    int poke_frame = 0;                      // FN2_NET_POKE=frame: side 1 spoils its state there, to test resyncs
    int survey_frame = 0;                    // FN2_NET_SURVEY=frame: a resync there that only lists the pages apart
    std::map<uint32_t, std::array<uint32_t, 32>> noise;  // side 0: guest page -> its words found apart while in step
    uint32_t noise_words = 0;
} g;

// FN2_NET_ROLLBACK=1 (both sides): in a fight, no input delay to speak of: each frame runs on a guess of the other
// side's controller (its last one known) when theirs has not come yet; when it comes and differs, the game goes back
// to that frame (rollback.cpp's ring of undo logs) and runs the frames since again, not drawn, with the real one
struct Rollback {
    std::map<uint32_t, In> guess;  // frame -> the other side's controller we guessed for it (this fight)
    uint32_t replay_to = 0;        // replaying, not drawn, up to this frame (the one we were at)
    uint32_t ring_from = 0;        // the first frame the ring can go back to
    uint32_t rollbacks = 0, replayed = 0, stalls = 0;
    uint32_t epoch = 0;            // the ring's epoch: frames count from 0 again in a new one
    uint8_t scene_flag = 0;        // 0x37C903 as it was before a replay (set while it runs: no scene is drawn)
} rb;
constexpr uint32_t kRbMax = 12;  // frames run on guesses at most; past that we wait, as lockstep does
// on for a session paired by a server whose owner turned rollback on (PEER says so, the same to both sides)
bool g_rb_session = false;
bool RbOn() {
    static const bool env = [] {
        const char* v = std::getenv("FN2_NET_ROLLBACK");
        return v && *v && *v != '0';
    }();
    return env || g_rb_session;
}
bool SameIn(const In& a, const In& b) { return std::memcmp(&a, &b, sizeof(In)) == 0; }

thread_local bool t_in_frame = false;   // inside the game's pad update: the pads read are this frame's
thread_local bool t_capturing = false;  // reading our own controller

bool EnvOn(const char* n) {
    const char* v = std::getenv(n);
    return v && *v && *v != '0';
}

void Init() {
    static bool done = false;
    if (done) return;
    done = true;
    const char* spec = std::getenv("FN2_NET");
    if (!spec || !*spec) return;
    unsigned local = 0, peer_port = 0;
    char ip[64] = {};
    if (std::sscanf(spec, "%u:%63[^:]:%u", &local, ip, &peer_port) != 3) {
        LOGR("net: FN2_NET wants local_port:peer_ip:peer_port, not %s", spec);
        return;
    }
    if (const char* s = std::getenv("FN2_NET_SIDE")) g.side = std::atoi(s) ? 1 : 0;
    if (const char* d = std::getenv("FN2_NET_DELAY")) g.delay = std::max(1, std::min(30, std::atoi(d)));
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    g.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_port = htons(uint16_t(local));
    me.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(g.sock, (sockaddr*)&me, sizeof me)) {
        LOGR("net: cannot bind UDP port %u (%d)", local, WSAGetLastError());
        return;
    }
    u_long nb = 1;
    ioctlsocket(g.sock, FIONBIO, &nb);
    g.peer.sin_family = AF_INET;
    g.peer.sin_port = htons(uint16_t(peer_port));
    inet_pton(AF_INET, ip, &g.peer.sin_addr);
    g.resync_on = EnvOn("FN2_NET_RESYNC");
    if (g.side == 0 && g.resync_on) {  // a resync's pages come over TCP: the same port number
        g.listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (bind(g.listen_sock, (sockaddr*)&me, sizeof me) || listen(g.listen_sock, 1)) {
            LOGR("net: cannot listen on TCP port %u (%d): no resyncs", local, WSAGetLastError());
            closesocket(g.listen_sock);
            g.listen_sock = INVALID_SOCKET;
        }
    }
    if (const char* p = std::getenv("FN2_NET_POKE")) g.poke_frame = std::atoi(p);
    if (const char* p = std::getenv("FN2_NET_SURVEY")) g.survey_frame = std::atoi(p);
    g.on = true;
    LOGR("net: side %d, port %u, peer %s:%u, delay %d frames", g.side, local, ip, peer_port, g.delay);
}

// FN2_NET_TRACE=1: a line per frame of the hashed state's parts and of who drew random numbers, kept in memory (the
// last 400) and written to the log when a desync is found, with the 100 after it
bool TraceOn() {
    static const bool on = EnvOn("FN2_NET_TRACE");
    return on;
}
std::deque<std::string> g_ring;
int g_after = 0;
void Trace(const char* fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    static const bool all = [] {
        const char* v = std::getenv("FN2_NET_TRACE");
        return v && std::strcmp(v, "2") == 0;
    }();  // FN2_NET_TRACE=2: every line to the log as it comes
    if (all || g_after > 0) {
        if (!all) g_after--;
        LOGR("net: %s", b);
        return;
    }
    g_ring.emplace_back(b);
    if (g_ring.size() > 400) g_ring.pop_front();
}
void DumpTrace() {
    if (!TraceOn()) return;
    LOGR("net: the last %zu frames before it:", g_ring.size());
    for (auto& l : g_ring) LOGR("net: %s", l.c_str());
    g_ring.clear();
    g_after = 100;
}

uint32_t Fnv(uint32_t h, const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}

// the state after the last frame: the four random streams, the twister's index and next word, game time, the pads
uint32_t StateHash() {
    uint32_t h = 2166136261u;
    // stream 0 (0x351FB4) is left out: presentation draws from it (commentary picks, crowd) on what has loaded or
    // is playing, which differs between machines; the fight itself draws from the others
    for (uint32_t a : {0x351FB8u, 0x351FBCu, 0x351FC0u, 0x353BC0u, 0x395E9Cu, 0x37DE1Cu, 0x37FE34u}) {
        uint32_t v = kernel::R32(a);
        h = Fnv(h, &v, 4);
    }
    uint32_t pads = 2166136261u;
    for (uint32_t a = 0x39CE90; a < 0x39CE90 + 0x90 * 2; a += 4) {
        uint32_t v = kernel::R32(a);
        h = Fnv(h, &v, 4);
        pads = Fnv(pads, &v, 4);
    }
    // both boxers' fight state, as the US game's online checksum has it (0x1067E0 there: 0x138 bytes from +0x130 of
    // each boxer, through the fight's boxer list, [0x360E4C] here, whose 0x1DCE0 gives boxer i)
    uint32_t boxer[2] = {2166136261u, 2166136261u};
    if (const uint32_t fight = kernel::R32(0x360E4C)) {
        const uint32_t list = kernel::R32(fight + 0x20);
        for (uint32_t i = 0; list && i < 2; i++) {
            const uint32_t b = kernel::R32(fight + 0x44) == 1 ? kernel::R32(list) : kernel::R32(list + i * 4);
            if (b >= 0x10000 && mem::IsCommitted(b + 0x130) && mem::IsCommitted(b + 0x130 + 0x137)) {
                boxer[i] = Fnv(boxer[i], kernel::HostPtr(b + 0x130), 0x138);
                h = Fnv(h, &boxer[i], 4);
            }
        }
    }
    // the match object (0x37FFD0, 0x1659B0's): its hash and the fields 0x163CF0 waits on
    uint32_t match = 2166136261u;
    if (TraceOn()) match = Fnv(match, kernel::HostPtr(0x37FFD0), 0xD40);
    if (TraceOn())
        Trace("e %u f %u match %08X ce4 %d d38 %d d3c %d f1c %X streams %08X %08X %08X %08X mt %08X %08X time %08X pads %08X boxers %08X %08X", g.epoch, g.frame, match,
              int32_t(kernel::R32(0x37FFD0 + 0xCE4)), int32_t(kernel::R32(0x37FFD0 + 0xD38)),
              int32_t(kernel::R32(0x37FFD0 + 0xD3C)), kernel::R32(0x37FFD0 + 0x1C), kernel::R32(0x351FB4), kernel::R32(0x351FB8), kernel::R32(0x351FBC), kernel::R32(0x351FC0),
              kernel::R32(0x353BC0), kernel::R32(0x395E9C), kernel::R32(0x37DE1C), pads, boxer[0], boxer[1]);
    return h;
}

In FromPad(const input::Pad& p) {
    In i;
    i.buttons = p.buttons;
    std::memcpy(i.analog, p.analog, 8);
    i.lx = p.lx, i.ly = p.ly, i.rx = p.rx, i.ry = p.ry;
    return i;
}

void ToPad(const In& i, input::Pad& p) {
    p.connected = true;
    p.wheel = false;
    p.buttons = i.buttons;
    std::memcpy(p.analog, i.analog, 8);
    p.lx = i.lx, p.ly = i.ly, p.rx = i.rx, p.ry = i.ry;
}

void LanStray(const void* p, int n, const sockaddr_in& from);

uint32_t NowMs() {
    static const auto start = std::chrono::steady_clock::now();
    return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
}

// inputs false: a packet without input (while waiting for the other side's state, our delay may still change)
void Send(uint32_t hash, bool inputs = true) {
    Packet pk{};
    pk.magic = kMagic;
    pk.epoch = g.epoch;
    pk.frame = g.frame + g.delay;
    pk.prev_closed = g.prev_closed;
    pk.hash_frame = hash ? g.frame : 0;  // 0: no hash yet
    pk.hash = hash;
    std::memcpy(pk.rng, g.my_rng, sizeof pk.rng);
    pk.epoch_delay = g.my_epoch_delay;
    pk.sent_ms = NowMs();
    pk.echo_ms = g.echo_ms;
    pk.echo_age = g.echo_ms ? uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now() - g.echo_at).count())
                            : 0;
    if (!inputs) pk.frame = 0;
    pk.resync_want = g.resync_want;
    pk.resync_epoch = g.resync_epoch;
    pk.resync_frame = g.resync_frame;
    for (size_t k = 0; k < g.shared_out.size() && k < 4; k++) pk.shared[k] = g.shared_out[k];
    for (int k = 0; k < kResend; k++) {
        auto it = g.mine.find(pk.frame - (kResend - 1) + k);
        if (it != g.mine.end()) pk.in[k] = it->second;
    }
    // FN2_NET_LOSS=percent of packets dropped, FN2_NET_LAG=ms each packet is held: a bad network, for tests
    static const int loss = std::getenv("FN2_NET_LOSS") ? std::atoi(std::getenv("FN2_NET_LOSS")) : 0;
    static const int lag = std::getenv("FN2_NET_LAG") ? std::atoi(std::getenv("FN2_NET_LAG")) : 0;
    static std::deque<std::pair<std::chrono::steady_clock::time_point, Packet>> held;
    static uint32_t lcg = 12345;  // the host's own, never the game's random streams
    const auto now = std::chrono::steady_clock::now();
    lcg = lcg * 1103515245u + 12345u;
    if (loss > 0 && int((lcg >> 16) % 100) < loss) {
        // dropped
    } else if (lag > 0) {
        held.emplace_back(now + std::chrono::milliseconds(lag), pk);
    } else {
        sendto(g.sock, (const char*)&pk, sizeof pk, 0, (const sockaddr*)&g.peer, sizeof g.peer);
    }
    while (!held.empty() && held.front().first <= now) {
        sendto(g.sock, (const char*)&held.front().second, sizeof(Packet), 0, (const sockaddr*)&g.peer, sizeof g.peer);
        held.pop_front();
    }
}

// side 0: both sides stop at a frame neither has reached (side 1 runs at most the delay ahead of our input, and
// every packet from now on names it), and copy our memory there
void ScheduleResync() {
    if (g.listen_sock == INVALID_SOCKET) return;
    g.resync_epoch = g.epoch;
    g.resync_frame = g.frame + 2 * uint32_t(g.delay) + 4;
    LOGR("net: resync set for epoch %u frame %u (we are at %u)", g.resync_epoch, g.resync_frame, g.frame);
}

void Receive() {
    // voice chat (voice.cpp): its packets out on the session's path, and in beside ours
    fn2::voice::Start();
    if (g.lan) {
        std::vector<uint8_t> v;
        while (fn2::voice::TakeOutgoing(v))
            sendto(g.sock, (const char*)v.data(), int(v.size()), 0, (const sockaddr*)&g.peer, sizeof g.peer);
    }
    struct {
        alignas(Packet) uint8_t raw[1500];
    } in;
    Packet& pk = *reinterpret_cast<Packet*>(in.raw);
    for (;;) {
        sockaddr_in from{};
        socklen_t from_len = sizeof from;
        const int n = recvfrom(g.sock, (char*)in.raw, sizeof in.raw, 0, (sockaddr*)&from, &from_len);
        if (n < 0) return;
        if (fn2::voice::IsVoice(in.raw, n)) {
            if (g.lan) fn2::voice::Incoming(in.raw, n);
            continue;
        }
        if (n != int(sizeof pk) || pk.magic != kMagic) {
            LanStray(&pk, n, from);
            continue;
        }
        g.heard = std::chrono::steady_clock::now();
        if (pk.epoch > 1) g.their_closed[pk.epoch - 1] = pk.prev_closed;
        if (pk.epoch > g.their_epoch) g.their_epoch = pk.epoch, g.their_newest = 0;
        if (pk.epoch == g.their_epoch) g.their_newest = std::max(g.their_newest, pk.frame);
        for (int k = 0; pk.frame && k < kResend; k++) {
            const int64_t f = int64_t(pk.frame) - (kResend - 1) + k;
            if (f >= 1) g.theirs.emplace(Key(pk.epoch, uint32_t(f)), pk.in[k]);
        }
        if (pk.sent_ms != g.echo_ms) g.echo_ms = pk.sent_ms, g.echo_at = std::chrono::steady_clock::now();
        if (pk.echo_ms) {
            const uint32_t rtt = NowMs() - pk.echo_ms - pk.echo_age;
            if (rtt < 5000) {
                g.rtt.push_back(rtt);
                if (g.rtt.size() > 200) g.rtt.pop_front();
            }
        }
        if (pk.epoch > 1 || g.lan) {
            std::array<uint32_t, kRng> r;
            std::memcpy(r.data(), pk.rng, sizeof pk.rng);
            if (pk.epoch_delay) {
                g.their_rng.emplace(pk.epoch, r);
                g.their_delay.emplace(pk.epoch, pk.epoch_delay);
            }
        }
        if (pk.hash_frame) g.their_hash[Key(pk.epoch, pk.hash_frame)] = pk.hash;
        for (const auto& v : pk.shared)
            if (g.side == 1 && v.epoch) g.shared_in[{v.epoch, v.frame, v.index}] = v.value;
        if (g.side == 0 && pk.resync_want > g.resyncs && pk.epoch == g.epoch && g.fight && !g.resync_frame)
            ScheduleResync();
        if (g.side == 1 && pk.resync_frame && pk.resync_epoch == g.epoch && pk.resync_frame > g.frame &&
            !g.resync_frame) {
            g.resync_epoch = pk.resync_epoch, g.resync_frame = pk.resync_frame;
            LOGR("net: resync agreed at epoch %u frame %u (we are at %u)", g.resync_epoch, g.resync_frame, g.frame);
        }
    }
}

void CheckHashes() {
    for (auto it = g.their_hash.begin(); it != g.their_hash.end();) {
        auto mine = g.my_hash.find(it->first);
        if (mine == g.my_hash.end()) {
            ++it;
            continue;
        }
        const uint32_t epoch = uint32_t(it->first >> 32);
        if (mine->second != it->second && g.desync_epoch != epoch) {
            g.desync_epoch = epoch;
            if (epoch == g.epoch) g.desynced = true;
            LOGR("net: desync at epoch %u frame %u: ours %08X, theirs %08X", uint32_t(it->first >> 32),
                 uint32_t(it->first), mine->second, it->second);
            DumpTrace();
            if (epoch == g.epoch && g.fight) {  // a fight (the menus part harmlessly)
                if (!g.resync_on) {
                } else if (g.side == 1) g.resync_want = g.resyncs + 1;
                else if (!g.resync_frame) ScheduleResync();
            }
        }
        g.my_hash.erase(mine);
        it = g.their_hash.erase(it);
    }
}

// their input for this frame: sent, or nothing pressed when they have left this epoch before reaching it
bool TheirInput(In& out) {
    if (g.frame <= uint32_t(g.delay)) {
        out = In{};
        return true;
    }
    auto it = g.theirs.find(Key(g.epoch, g.frame));
    if (it != g.theirs.end()) {
        out = it->second;
        return true;
    }
    auto closed = g.their_closed.find(g.epoch);
    if (closed != g.their_closed.end() && g.frame > closed->second) {
        out = In{};
        return true;
    }
    return false;
}

// FN2_NET_TRACE: who drew from the random streams since the last frame, a line per frame
std::map<uint64_t, uint32_t> g_draws;  // stream function << 32 | caller -> count
void CountDraw(uint32_t fn, uint32_t ret) {
    if (!TraceOn()) return;
    g_draws[uint64_t(fn) << 32 | ret]++;
}
void FlushDraws() {
    if (g_draws.empty()) return;
    {
        std::string s;
        char b[48];
        for (auto& [k, n] : g_draws) {
            std::snprintf(b, sizeof b, " %X<%X*%u", uint32_t(k >> 32), uint32_t(k), n);
            s += b;
        }
        Trace("draws before e %u f %u:%s", g.epoch, g.frame, s.c_str());
    }
    g_draws.clear();
}

// a resync: side 1 sends a hash of each guest page it has (the title's memory: the user range and the console's
// 64 MB, not the stacks, the kernel's first megabyte or the host's buffers), side 0 sends back each page of its own
// that differs, over TCP. Both game threads stand at the start of the same frame.
bool SendAll(SOCKET s, const void* p, size_t n) {
    const char* c = (const char*)p;
    while (n) {
        const int k = send(s, c, int(std::min<size_t>(n, 1 << 20)), 0);
        if (k <= 0) return false;
        c += k, n -= size_t(k);
    }
    return true;
}
bool RecvAll(SOCKET s, void* p, size_t n) {
    char* c = (char*)p;
    while (n) {
        const int k = recv(s, c, int(std::min<size_t>(n, 1 << 20)), 0);
        if (k <= 0) return false;
        c += k, n -= size_t(k);
    }
    return true;
}
uint64_t PageHash(uint32_t va) {
    const uint64_t* w = (const uint64_t*)kernel::HostPtr(va);
    uint64_t h = 0x9E3779B97F4A7C15ull;
    for (uint32_t i = 0; i < mem::kPage / 8; i++) h = (h ^ w[i]) * 0x100000001B3ull + (h >> 29);
    return h;
}
template <class F>
void ForEachPage(F f) {
    for (uint32_t va = mem::kUserLow; va < mem::kUserHigh; va += mem::kPage)
        if (mem::IsCommitted(va)) f(va);
    for (uint32_t va = mem::kContiguousBase + mem::kKernelDataSize; va < mem::kContiguousBase + mem::kPhysicalSize;
         va += mem::kPage)
        f(va);
}
struct PageEntry {
    uint32_t va;
    uint32_t pad;
    uint64_t hash;
};

void Resync(bool dry) {
    const auto start = std::chrono::steady_clock::now();
    SOCKET s = INVALID_SOCKET;
    if (g.side == 0) {
        fd_set fs;
        FD_ZERO(&fs);
        FD_SET(g.listen_sock, &fs);
        timeval tv{15, 0};
        if (select(int(g.listen_sock) + 1, &fs, nullptr, nullptr, &tv) == 1) s = accept(g.listen_sock, nullptr, nullptr);
    } else {
        while (std::chrono::steady_clock::now() - start < std::chrono::seconds(15)) {
            s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (!connect(s, (const sockaddr*)&g.peer, sizeof g.peer)) break;
            closesocket(s);
            s = INVALID_SOCKET;
            Sleep(20);
        }
    }
    if (s == INVALID_SOCKET) {
        LOGR("net: resync at epoch %u frame %u: no TCP connection to the other side", g.epoch, g.frame);
        return;
    }
    u_long blocking = 0;
    ioctlsocket(s, FIONBIO, &blocking);
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
    uint32_t sent_pages = 0, total = 0;
    bool ok = true;
    uint32_t words = 0;
    if (g.side == 1) {
        std::vector<PageEntry> list;
        ForEachPage([&](uint32_t va) { list.push_back({va, 0, PageHash(va)}); });
        const uint32_t n = uint32_t(list.size());
        ok = SendAll(s, &n, 4) && SendAll(s, list.data(), list.size() * sizeof(PageEntry));
        total = n;
        std::vector<uint32_t> page(mem::kPage / 4), asked;
        std::array<uint32_t, 32> mask;
        for (;;) {
            uint32_t va = 0;
            if (!ok || !RecvAll(s, &va, 4)) {
                ok = false;
                break;
            }
            if (va == 0) break;
            if (dry) {  // a survey: side 0 wants this page as we have it
                asked.push_back(va);
                continue;
            }
            if (!RecvAll(s, page.data(), mem::kPage) || !RecvAll(s, mask.data(), sizeof mask)) {
                ok = false;
                break;
            }
            if (!mem::IsCommitted(va)) mem::Commit(va, mem::kPage);
            uint32_t* w = (uint32_t*)kernel::HostPtr(va);
            for (uint32_t i = 0; i < mem::kPage / 4; i++)
                if (!(mask[i >> 5] >> (i & 31) & 1) && w[i] != page[i]) w[i] = page[i], words++;
            sent_pages++;
        }
        for (uint32_t va : asked) ok = ok && SendAll(s, kernel::HostPtr(va), mem::kPage);
        if (dry) sent_pages = uint32_t(asked.size());
        char c;
        recv(s, &c, 1, 0);  // side 0 closes once it has it all
    } else {
        uint32_t n = 0;
        ok = RecvAll(s, &n, 4) && n < (1u << 22);
        std::vector<PageEntry> list(ok ? n : 0);
        ok = ok && RecvAll(s, list.data(), list.size() * sizeof(PageEntry));
        std::map<uint32_t, uint64_t> theirs;
        for (auto& e : list) theirs[e.va] = e.hash;
        std::vector<uint32_t> asked;
        static const std::array<uint32_t, 32> kNone{};
        ForEachPage([&](uint32_t va) {
            total++;
            auto it = theirs.find(va);
            if (!ok || (it != theirs.end() && it->second == PageHash(va))) return;
            if (dry) {
                asked.push_back(va);
                ok = SendAll(s, &va, 4);
                return;
            }
            // the words found apart while in step are the game's own (drawing, sound, streaming: other threads and
            // timing), not the fight's: never copied, which would pull the ground from under those threads
            auto m = g.noise.find(va);
            ok = SendAll(s, &va, 4) && SendAll(s, kernel::HostPtr(va), mem::kPage) &&
                 SendAll(s, (m != g.noise.end() ? m->second : kNone).data(), sizeof kNone);
            sent_pages++;
        });
        const uint32_t end = 0;
        ok = ok && SendAll(s, &end, 4);
        std::vector<uint32_t> page(mem::kPage / 4);
        for (uint32_t va : asked) {
            if (!ok || !RecvAll(s, page.data(), mem::kPage)) {
                ok = false;
                break;
            }
            sent_pages++;
            if (g.desynced) continue;
            const uint32_t* w = (const uint32_t*)kernel::HostPtr(va);
            for (uint32_t i = 0; i < mem::kPage / 4; i++) {
                if (w[i] == page[i]) continue;
                auto& m = g.noise[va];
                if (!(m[i >> 5] >> (i & 31) & 1)) m[i >> 5] |= 1u << (i & 31), g.noise_words++, words++;
            }
        }
    }
    closesocket(s);
    if (dry) {
        LOGR("net: survey at epoch %u frame %u: %u of %u pages apart%s, %u new words apart, %u in all, in %lld ms",
             g.epoch, g.frame, sent_pages, total, g.desynced ? " (desynced: not counted)" : "", words, g.noise_words,
             (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
        return;
    }
    g.resyncs++;
    LOGR("net: resync %u at epoch %u frame %u %s: %u of %u pages apart (%u words copied) in %lld ms", g.resyncs, g.epoch,
         g.frame, ok ? "done" : "FAILED", sent_pages, total, words,
         (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    // hashes from before it mean nothing now; a later parting is reported (and mended) again
    g.my_hash.clear();
    g.their_hash.clear();
    g.desynced = false;
    g.desync_epoch = 0;
    g.resync_want = 0;
}

// the game's pad update starts a frame; poller 1 the menus', 2 the fight's
// a LAN session whose other side went quiet (closed, crashed, or the network dropped it): the session ends and this
// copy plays on alone, our controller as player one
bool LanSilent() {
    if (!g.lan) return false;
    const auto now = std::chrono::steady_clock::now();
    if (g.ending) {
        if (now - g.heard < std::chrono::milliseconds(500) && now - g.ending_at < std::chrono::seconds(3)) return false;
        LOGR("net: LAN: the host's back out ends the session at epoch %u frame %u", g.epoch, g.frame);
        g.on = g.lan = g.lan_enter = g.lan_hold = g.ending = false;
        fn2::ClassicLoadingOverride(-1);
        if (g.sock != INVALID_SOCKET) closesocket(g.sock);
        g.sock = INVALID_SOCKET;
        fn2::LanRulesLeave();
        ::Speak(fn2::OnlineSessionOver() ? "Back to the lobby." : "LAN session ended.");
        return true;
    }
    if (now - g.heard < std::chrono::seconds(10)) return false;
    LOGR("net: LAN: nothing from the other copy for 10 s at epoch %u frame %u, the session ends", g.epoch, g.frame);
    g.on = g.lan = g.lan_enter = g.lan_hold = false;
    fn2::ClassicLoadingOverride(-1);
    if (g.sock != INVALID_SOCKET) closesocket(g.sock);
    g.sock = INVALID_SOCKET;
    ::Speak(fn2::OnlineSessionOver() ? "The other player left. Back to the lobby." : "The other player left. The LAN session has ended.");
    return true;
}

void Step(int poller) {
    FlushDraws();
    if (g.on && g.ending && LanSilent()) return;  // the host's back out: over once the joiner is quiet, or 3 s on
    {  // the match object's phase words, logged as they change
        static uint32_t last[3] = {1, 1, 1};
        const uint32_t now[3] = {kernel::R32(0x37FFD0 + 0xCE4), kernel::R32(0x37FFD0 + 0xD38), kernel::R32(0x37FFD0 + 0xD3C)};
        if (std::memcmp(now, last, sizeof now)) {
            LOGR("net: match phase %d %d %d at epoch %u frame %u", int32_t(now[0]), int32_t(now[1]), int32_t(now[2]),
                 g.epoch, g.frame);
            std::memcpy(last, now, sizeof now);
        }
    }
    // the game's 100 Hz clock (0x2346C0's thread, which no longer counts in a net game): two ticks a 50 Hz frame,
    // so what it schedules (0x234010's timed calls, elapsed-tick reads through 0x233E50/0x233E60) falls on the same
    // frame on both sides
    kernel::W32(0x39D270, kernel::R32(0x39D270) + kTicksPerFrame);
    kernel::W32(0x39D274, kernel::R32(0x39D274) + kTicksPerFrame);
    // a fight starts when game time leaves 0 (its first update has run) and ends when it goes back to 0: the same
    // point of the game on both sides, whatever the frame counts of the load before it
    static uint32_t prev_time = 0;
    const uint32_t time = kernel::R32(0x37DE1C);
    // and a menu screen starts one when it comes up (FeInitScreen): a press made while one side still loads it would
    // otherwise reach the old screen there and the new one on the other side
    const bool time_edge = (prev_time == 0) != (time == 0);
    const bool screen_edge = g.screen_edge;
    g.screen_edge = false;
    const bool edge = (time_edge || screen_edge) && g.frames_total > 0;
    prev_time = time;
    if (edge) {
        g.prev_closed = g.frame;
        g.fight = time != 0;
        LOGR("net: epoch %u ends at frame %u (%s), epoch %u starts", g.epoch, g.frame,
             time_edge ? (time ? "a fight starts" : "the fight ends") : "a screen came up", g.epoch + 1);
        g.epoch++;
        g.frame = 0;
        g.resync_want = 0;
        g.mine.clear();
    }
    g.poller = poller;
    g.frame++;
    g.frames_total++;
    // a new epoch (a load just ended): the load drew random numbers on a clock, so side 1 takes side 0's state
    if (g.frame == 1 && (g.epoch > 1 || g.lan)) {
        if (g.side == 0) {
            for (int k = 0; k < kRng; k++) g.my_rng[k] = kernel::R32(kRngAt[k]);
            // the input delay: half the round trip at its recent peak, plus 30 ms for a lost packet's resend, in 20 ms
            // frames, and one more; FN2_NET_DELAY set fixes it
            // (the 90th percentile of the last 200: a load holds packets in the socket and makes a few look slow)
            int d = g.delay;
            double p90 = -1;
            if (!g.rtt.empty()) {
                std::vector<uint32_t> v(g.rtt.begin(), g.rtt.end());
                std::sort(v.begin(), v.end());
                p90 = v[v.size() * 9 / 10];
            }
            if (!std::getenv("FN2_NET_DELAY") && p90 >= 0) d = std::clamp(int(std::ceil((p90 / 2 + 30) / 20.0)) + 1, 2, 15);
            if (RbOn() && g.fight) d = std::getenv("FN2_NET_RB_DELAY") ? std::clamp(std::atoi(std::getenv("FN2_NET_RB_DELAY")), 1, 8) : 1;
            g.delay = d;
            g.my_epoch_delay = uint32_t(d);
            LOGR("net: epoch %u: round trip %.0f ms (90th percentile of %zu), input delay %d frames", g.epoch, p90,
                 g.rtt.size(), d);
        } else {
            auto last_note = std::chrono::steady_clock::now();
            auto last_send = last_note - std::chrono::seconds(1);
            while (!g.their_rng.count(g.epoch)) {
                const auto now = std::chrono::steady_clock::now();
                if (now - last_send >= std::chrono::milliseconds(4)) Send(0, false), last_send = now;
                Receive();
                if (LanSilent()) return;
                if (now - last_note >= std::chrono::seconds(5)) {
                    LOGR("net: epoch %u waits for the other side's random state", g.epoch);
                    last_note = now;
                }
                Sleep(1);
            }
            const auto& r = g.their_rng[g.epoch];
            int changed = 0;
            for (int k = 0; k < kRng; k++) changed += kernel::R32(kRngAt[k]) != r[k], kernel::W32(kRngAt[k], r[k]);
            g.delay = int(g.their_delay[g.epoch]);
            LOGR("net: epoch %u takes the other side's random state (%d of %d differed), input delay %d frames",
                 g.epoch, changed, kRng, g.delay);
        }
        g.desynced = false;
    }
    if (g.resync_frame && g.resync_epoch != g.epoch) g.resync_frame = 0;  // a new epoch hands over its state anyway
    if (g.resync_frame && g.frame == g.resync_frame) {
        Resync(false);
        g.resync_frame = 0;
    }
    // a survey: in a fight, a little after the bell and every minute, the pages apart while in step; both sides
    // stop for it at the same frame
    if (g.resync_on && g.fight && !g.resync_frame &&
        (g.frame == 300 || g.frame % 3000 == 0 || (g.survey_frame && g.frame == uint32_t(g.survey_frame))))
        Resync(true);
    if (g.poke_frame && g.side == 1 && g.fight && g.frame == uint32_t(g.poke_frame)) {
        kernel::W32(0x351FB8, kernel::R32(0x351FB8) ^ 0x5A5A5A5A);  // a fight random stream, spoilt
        LOGR("net: FN2_NET_POKE: spoilt random stream 1 at epoch 2 frame %u", g.frame);
    }
    const uint32_t hash = StateHash();
    // an epoch's first frames still hold the frame before it, which differs: compared from the frame after the delay
    const bool guessed = RbOn() && !rb.guess.empty() && rb.guess.begin()->first < g.frame;  // state built on a guess
    if (g.frame > uint32_t(g.delay) + 1 && !guessed) g.my_hash[Key(g.epoch, g.frame)] = hash;
    const bool replaying = rb.replay_to && g.frame < rb.replay_to;
    // FN2_NET_RB_FAST: a replayed frame draws nothing: the draw task 0x10C4B0 skips the scene while 0x37C903 is set,
    // and its tail 0x10C390 the rest when 0x37C901 is (and clears it). Off by default: what that skips also draws
    // from the random streams (a knockdown's effects, 0x11ADBB's), so a replay over one parts the sides
    static const bool fast = std::getenv("FN2_NET_RB_FAST") != nullptr;
    if (fast && rb.replay_to && g.frame >= rb.replay_to) {
        *static_cast<uint8_t*>(kernel::HostPtr(0x37C901)) = 0;  // drawn again from here
        *static_cast<uint8_t*>(kernel::HostPtr(0x37C903)) = rb.scene_flag;
    }
    if (rb.replay_to && g.frame >= rb.replay_to) rb.replay_to = 0;
    static const bool no_scene = std::getenv("FN2_NET_RB_NOSCENE") != nullptr;
    if (fast && replaying) {
        *static_cast<uint8_t*>(kernel::HostPtr(0x37C901)) = 1;
        if (no_scene) *static_cast<uint8_t*>(kernel::HostPtr(0x37C903)) = 1;
    }
    if (g.frame == 1)
        for (uint32_t f = 1; f <= uint32_t(g.delay); f++) g.mine[f] = In{};
    In in;
    if (!replaying) {
    t_capturing = true;
    const input::Pad local = input::Poll(0);
    t_capturing = false;
    in = FromPad(local);
    // a LAN session starts with the popup's press often still held: our controller counts once it has been let go
    if (g.lan_hold) {
        const bool rest = !in.buttons && std::all_of(in.analog, in.analog + 8, [](uint8_t a) { return a < 32; });
        if (rest) g.lan_hold = false;
        else in = In{};
    }
    g.mine[g.frame + g.delay] = in;
    }
    const auto start = std::chrono::steady_clock::now();
    auto last_send = start - std::chrono::seconds(1);
    auto last_note = start;
    In theirs;
    const bool guessing = RbOn() && g.fight && rb.ring_from && g.frame > uint32_t(g.delay);
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (now - last_send >= std::chrono::milliseconds(4) && !replaying) {
            Send(guessed ? 0 : hash);  // a state built on a guess is not compared
            last_send = now;
        }
        Receive();
        if (TheirInput(theirs)) {
            if (guessing) rb.guess.erase(g.frame);
            break;
        }
        // rollback: on a guess, unless too many frames already are. Guesses their real controller has come for
        // meanwhile no longer count: the right ones dropped; a wrong one is gone back to at the next frame anyway
        bool wrong = false;
        while (guessing && !rb.guess.empty() && !wrong) {
            auto real = g.theirs.find(Key(g.epoch, rb.guess.begin()->first));
            if (real == g.theirs.end()) break;
            if (SameIn(real->second, rb.guess.begin()->second)) rb.guess.erase(rb.guess.begin());
            else wrong = true;
        }
        if (guessing && (rb.guess.empty() || wrong || g.frame - rb.guess.begin()->first < kRbMax)) {
            auto it = g.theirs.lower_bound(Key(g.epoch, 0));
            auto last = g.theirs.lower_bound(Key(g.epoch, g.frame));
            theirs = it == last ? In{} : std::prev(last)->second;  // their newest known before this frame
            rb.guess[g.frame] = theirs;
            break;
        }
        if (guessing && now == start) rb.stalls++;
        if (LanSilent()) return;
        if (now - last_note >= std::chrono::seconds(5)) {
            LOGR("net: epoch %u frame %u waits for the other side (they are at epoch %u frame %u)", g.epoch, g.frame,
                 g.their_epoch, g.their_newest);
            last_note = now;
        }
        Sleep(1);
    }
    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    g.waited_ms += waited;
    if (RbOn() && g.fight && waited > 100)
        LOGR("net: rollback: frame %u waited %lld ms for the other side (their newest %u, %zu guesses from %u, replaying %d)",
             g.frame, (long long)waited, g.their_newest, rb.guess.size(), rb.guess.empty() ? 0u : rb.guess.begin()->first,
             int(replaying));
    CheckHashes();
    g.cur[g.side] = g.mine[g.frame];
    g.cur[1 - g.side] = theirs;
    // a LAN session's first epoch only leaves the title menu (the popup's press may still be held): nothing pressed
    if (g.lan && g.epoch == 1) g.cur[0] = g.cur[1] = In{};
    {  // who pressed something new this frame
        static In prev[2];
        const auto now = std::chrono::steady_clock::now();
        for (int k = 0; k < 2; k++) {
            const In& a = g.cur[k];
            const In& b = prev[k];
            bool fresh = (a.buttons & ~b.buttons) != 0;
            for (int i = 0; i < 8; i++) fresh |= a.analog[i] >= 128 && b.analog[i] < 128;
            auto past = [](int16_t v) { return v > 16000 ? 1 : v < -16000 ? -1 : 0; };
            fresh |= past(a.lx) && past(a.lx) != past(b.lx);
            fresh |= past(a.ly) && past(a.ly) != past(b.ly);
            if (fresh) g.pressed[k] = now;
            prev[k] = a;
        }
    }
    if (g.frame > 64) g.mine.erase(g.mine.begin(), g.mine.lower_bound(g.frame - 64));
    g.theirs.erase(g.theirs.begin(), g.theirs.lower_bound(Key(g.epoch, g.frame > 64 ? g.frame - 64 : 0)));
    if (g.frames_total % 500 == 0) {
        LOGR("net: epoch %u frame %u hash %08X, waited %llu ms in the last 500 frames%s", g.epoch, g.frame, hash,
             (unsigned long long)g.waited_ms, g.desynced ? " (desynced)" : "");
        g.waited_ms = 0;
    }
}
}  // namespace

// src/common/test_pad.cpp: every polled pad. In a net game ports 0 and 1 are the two sides' controllers (connected
// always, so the game sees both), the others empty.
void NetPad(int port, input::Pad& pad) {
    Init();
    if (!g.on || t_capturing) return;
    if (port > 1) {
        pad = input::Pad{};
        return;
    }
    if (!t_in_frame) {  // the port watcher thread and the like: both plugged in, nothing pressed
        pad = input::Pad{};
        pad.connected = true;
        return;
    }
    ToPad(g.cur[port], pad);
}

void NoteDraw(uint32_t fn, uint32_t ret) { CountDraw(fn, ret); }
std::string GuestStack(uint32_t esp) {
    std::string s;
    char b[16];
    for (uint32_t at = esp; at < esp + 0x400 && (at & 0xFFFF) != 0; at += 4) {  // not past the stack's 64 KB
        const uint32_t v = kernel::R32(at);
        auto at_ = [&](uint32_t k) { return *(const uint8_t*)kernel::HostPtr(v - k); };
        const auto modrm2 = [](uint8_t m) { return (m & 0x38) == 0x10; };  // FF /2: call
        if (v >= 0x11000 && v < 0x2C4000 &&
            (at_(5) == 0xE8 || (at_(2) == 0xFF && modrm2(at_(1)) && (at_(1) >> 6) != 1 && (at_(1) >> 6) != 2) ||
             (at_(3) == 0xFF && modrm2(at_(2)) && (at_(2) >> 6) == 1) ||
             (at_(6) == 0xFF && modrm2(at_(5)) && ((at_(5) >> 6) == 2 || at_(5) == 0x15)))) {
            std::snprintf(b, sizeof b, " %X", v);
            s += b;
        }
    }
    return s;
}

// FN2_NET_TRACE: a scripted scene told to end (0x146560 sets its +0x6C; 0x1483C0 then ends it), and from where
void NoteSceneEnd(uint32_t obj, uint32_t esp) {
    if (!TraceOn()) return;
    LOGR("net: scene %08X told to end at step %d, e %u f %u, stack%s", obj, int32_t(kernel::R32(obj + 0x54)), g.epoch,
         g.frame, GuestStack(esp).c_str());
}

// FN2_NET_TRACE: a scripted scene's tick (0x148CF0): its state +0x4C/+0x50, step +0x54 of [+0x40]+8, waits +0x1B4/+0x1B8
void NoteScene(uint32_t obj) {
    if (!TraceOn() || !obj) return;
    static std::map<uint32_t, std::array<uint32_t, 5>> seen;
    const uint32_t list = kernel::R32(obj + 0x40);
    const std::array<uint32_t, 5> now{kernel::R32(obj + 0x4C), kernel::R32(obj + 0x50), kernel::R32(obj + 0x1B4),
                                       kernel::R32(obj + 0x1B8), list ? kernel::R32(list + 8) : 0};
    {  // an event's first step or length changed while the scene runs
        static std::map<uint32_t, std::vector<uint32_t>> ev;
        std::vector<uint32_t> cur;
        const uint32_t n = list ? std::min<uint32_t>(kernel::R32(list + 0x10), 64) : 0, at = kernel::R32(obj + 0x44);
        for (uint32_t k = 0; k < n; k++) cur.push_back(kernel::R32(at + k * 0x18 + 4)), cur.push_back(kernel::R32(at + k * 0x18 + 8));
        auto& old = ev[obj];
        if (old.size() == cur.size() && now[0] == 3)
            for (size_t k = 0; k < cur.size(); k += 2)
                if (old[k] != cur[k] || old[k + 1] != cur[k + 1])
                    LOGR("net: scene %08X event %zu (%08X) now %d+%d, was %d+%d, at step %d, e %u f %u", obj, k / 2,
                         at + uint32_t(k / 2) * 0x18, int32_t(cur[k]), int32_t(cur[k + 1]), int32_t(old[k]),
                         int32_t(old[k + 1]), int32_t(kernel::R32(obj + 0x54)), g.epoch, g.frame);
        old = cur;
    }
    auto& was = seen[obj];
    if (was == now) return;
    was = now;
    LOGR("net: scene %08X state %d next %d wait %X count %d steps %d at step %d, e %u f %u", obj, int32_t(now[0]),
         int32_t(now[1]), now[2], int32_t(now[3]), int32_t(now[4]), int32_t(kernel::R32(obj + 0x54)), g.epoch, g.frame);
    if (now[0] == 3 && list) {  // its events: kind, first step, steps, and what they carry (+0x14's kind byte +0x25)
        const uint32_t n = std::min<uint32_t>(kernel::R32(list + 0x10), 64), at = kernel::R32(obj + 0x44);
        std::string t;
        char b[64];
        for (uint32_t k = 0; k < n; k++) {
            const uint32_t e = at + k * 0x18, d = kernel::R32(e + 0x14);
            std::snprintf(b, sizeof b, " %u:%d+%d/%X/%u", kernel::R32(e), int32_t(kernel::R32(e + 4)),
                          int32_t(kernel::R32(e + 8)), kernel::R32(e + 0xC), d ? *(uint8_t*)kernel::HostPtr(d + 0x25) : 0);
            t += b;
        }
        LOGR("net: scene %08X events%s", obj, t.c_str());
    }
}

void NoteFlow(uint32_t obj, uint32_t esp) {
    if (!TraceOn() || !obj) return;
    static uint32_t last[4];
    const uint32_t mgr = kernel::R32(0x37FCC4);
    const uint32_t now[4] = {obj, kernel::R32(obj + 0x24), kernel::R32(obj + 0x28),
                             mgr ? uint32_t(*(const uint8_t*)kernel::HostPtr(mgr + 0x1D6)) : 0xFFu};
    if (std::memcmp(now, last, sizeof now)) {
        LOGR("net: flow %08X state %d sub %d busy %u at e %u f %u, message %d, stack%s", now[0], int32_t(now[1]),
             int32_t(now[2]), now[3], g.epoch, g.frame, int32_t(kernel::R32(esp + 4)), GuestStack(esp).c_str());
        std::memcpy(last, now, sizeof now);
    }
}
void NoteStep(uint32_t v) {
    if (!TraceOn()) return;
    std::string t;
    char b[32];
    for (uint32_t k = 0; k < 8; k++) {
        const uint32_t w = kernel::R32(v - 4 + 4 * k);
        float f;
        std::memcpy(&f, &w, 4);
        std::snprintf(b, sizeof b, " %08X(%g)", w, f);
        t += b;
    }
    Trace("step at %08X:%s at e %u f %u", v - 4, t.c_str(), g.epoch, g.frame);
}
void NoteState(const char* which, uint32_t v, uint32_t ret) {
    if (TraceOn()) Trace("state %s = %d from %X at e %u f %u", which, int32_t(v), ret, g.epoch, g.frame);
}

// FN2_NET_STACK=caller: the guest stack's likely return addresses each time that caller draws (20 times at most)
void NoteStack(uint32_t ret, uint32_t esp) {
    static const uint32_t want = std::getenv("FN2_NET_STACK") ? std::strtoul(std::getenv("FN2_NET_STACK"), nullptr, 16) : 0;
    static int times = 0;
    if (!want || ret != want || times >= 20) return;
    times++;
    std::string s;
    char b[16];
    for (uint32_t at = esp; at < esp + 0x400 && (at & 0xFFFF) != 0; at += 4) {  // not past the stack's 64 KB
        const uint32_t v = kernel::R32(at);
        if (v >= 0x11000 && v < 0x2C4000 && *(const uint8_t*)kernel::HostPtr(v - 5) == 0xE8) {
            std::snprintf(b, sizeof b, " %X", v);
            s += b;
        }
    }
    LOGR("net: stack at e %u f %u for %X:%s", g.epoch, g.frame, ret, s.c_str());
}

uint32_t Seed() {
    Init();
    if (!g.on) return 0;
    LOGR("net: random streams seeded with %08X", 0x2005F2u);
    return 0x2005F2u;
}

bool On() {
    Init();
    return g.on;
}

// LAN PLAY (the title menu's popup, menus.cpp). The host listens on UDP port 41950 (FN2_NET_PORT=another); a joining
// copy calls out from a port of its own to the whole network (broadcast), to this PC (another copy on it) and to
// FN2_NET_JOIN's address when set (a VPN, the internet), until a host answers it. A host takes the first caller of
// its own build; both begin a session at their next menu frame, the host as side 0 (port 0, the red corner's
// controller), the joiner side 1. In its first frame both leave the popup for Play Now's controller select, so
// their menus run from one point with the same two controllers; epoch 1 then hands over the random state as later
// ones do (the menus' own state, such as the profile, still differs: harmless there).
namespace {
constexpr uint32_t kLanMagic = 0x4C324E46;
constexpr uint32_t kLanVersion = uint32_t(sizeof(Packet)) * 100 + kRng;  // a copy of another build is not taken
struct LanHello {
    uint32_t magic, kind, version, nonce;  // kind 1: a joiner looking, 2: the host taking it
    int8_t rules[12];                      // kind 2: the fight's rules (lan_rules.cpp)
};
struct Lan {
    int role = 0;  // 1 host, 2 joiner
    uint32_t nonce = 0;
    uint16_t port = 41950;
    std::chrono::steady_clock::time_point last{};
    sockaddr_in join_to{};  // FN2_NET_JOIN
} lan;

void LanBegin(int side, const sockaddr_in& peer) {
    g.side = side;
    g.peer = peer;
    g.on = g.lan = g.lan_enter = true;
    g.heard = std::chrono::steady_clock::now();
    g.fight = g.screen_edge = false;
    g.lan_hold = true;
    g.epoch = 1, g.frame = 0, g.frames_total = 0, g.prev_closed = 0;
    g.mine.clear(), g.theirs.clear(), g.my_hash.clear(), g.their_hash.clear(), g.their_closed.clear();
    g.their_rng.clear(), g.their_delay.clear(), g.rtt.clear();
    char ip[64] = {};
    inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip);
    LOGR("net: LAN session begins: side %d, the other copy at %s:%u", side, ip, ntohs(peer.sin_port));
}

bool LanSocket(uint16_t port) {
    static bool wsa = false;
    if (!wsa) {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
        wsa = true;
    }
    if (g.sock != INVALID_SOCKET) closesocket(g.sock);
    g.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_port = htons(port);
    me.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(g.sock, (sockaddr*)&me, sizeof me)) {
        LOGR("net: LAN: cannot bind UDP port %u (%d)", port, WSAGetLastError());
        closesocket(g.sock);
        g.sock = INVALID_SOCKET;
        return false;
    }
    u_long nb = 1;
    ioctlsocket(g.sock, FIONBIO, &nb);
    int yes = 1;  // an int both on Windows (BOOL) and off it
    setsockopt(g.sock, SOL_SOCKET, SO_BROADCAST, (const char*)&yes, sizeof yes);
    return true;
}

void LanSend(uint32_t kind, uint32_t nonce, const sockaddr_in& to) {
    LanHello h{kLanMagic, kind, kLanVersion, nonce, {}};
    if (kind == 2) fn2::LanRulesOut(h.rules);
    sendto(g.sock, (const char*)&h, sizeof h, 0, (const sockaddr*)&to, sizeof to);
}

sockaddr_in LanAddr(uint32_t ip_host_order, uint16_t port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(ip_host_order);
    return a;
}

// a packet that is not a lockstep one, in a session: the joiner still calling (the host's answer was lost)
void LanStray(const void* p, int n, const sockaddr_in& from) {
    if (!g.lan || g.side != 0 || n != int(sizeof(LanHello))) return;
    const LanHello& h = *static_cast<const LanHello*>(p);
    if (h.magic == kLanMagic && h.kind == 1 && h.nonce == lan.nonce) LanSend(2, h.nonce, g.peer);
    (void)from;
}
}  // namespace


// ONLINE (menus.cpp): a server of the player's choosing (server/fn2_server.py; its address typed in, never built in)
// pairs a host and a joiner by a four-letter code and tells each the other's public and local address. Both then call
// each other on those (hole punching: the joiner sends the LAN hello, the host sends punches so its own router lets
// the joiner's in); after 2 s the joiner also calls through the server, which forwards the packets of a paired couple
// unchanged (the relay). Whichever hello arrives first sets the path; the session is then the LAN one.
//
// Protocol 3 (accounts): INFO3 gives the server's public key; after it every message is sealed with the key this game
// run shares with that server (crypto.h), and the account requests (OnlineAsk: an email checked, a registration, a
// sign-in) are answered by request id. Hosting and joining then need the sign-in made under the same key.
namespace {
constexpr uint16_t kServerPort = 41960;
struct Sealing {  // this game run's key pair, and the key shared with the server last asked (kept across stages)
    bool made = false, ready = false;
    uint8_t secret[32]{}, pub[32]{}, server_pub[32]{}, key[32]{};
    sockaddr_in server{};
} sealing;
struct Online {
    enum Stage { kOff, kInfo, kHost, kJoin, kPunch, kDone, kFailed, kAsk };
    bool on = false;
    Stage stage = kOff;
    sockaddr_in server{};
    uint32_t nonce = 0, session = 0;
    std::string code, name, error, invite;  // invite: the player's invite code for this server (8 letters and digits)
    int players = 0;
    bool invite_refused = false;
    sockaddr_in cand[2]{};  // the other player's public and local address
    std::chrono::steady_clock::time_point began{}, last{}, punch_began{};
    bool relayed = false;
    std::string pinned;        // the server's key as saved (hex; empty: none yet)
    std::string peer_nick;     // protocol 3: the other player's nickname
    std::string rules;         // protocol 3: the host's rules, for the server's join list
    bool priv = false;         // a private fight: left out of the join list, joined by its code
    int classic = 0;           // INFO3_R's classic loading seconds (after the name)
    int flags2 = 1;            // INFO3_R's second flags byte (after those): 1 a MORE menu, 2 the server's own tracks
                               // (older servers send none: a MORE menu, no tracks)
    int flags = 0;             // INFO3_R's flags (1: accounts, 2: the server emails FN codes)
    uint8_t ask_type = 0;      // the account request out (kAsk), its fields, and its answer
    std::vector<uint8_t> ask_fields, answer;
    bool answered = false;
} online;
std::mutex online_lock;  // the menus read the state on their own thread

void OnlineFail(const std::string& why) {
    online.stage = Online::kFailed;
    online.error = why;
    LOGR("net: online: %s", why.c_str());
}

void ServerSend(uint8_t type, const std::vector<uint8_t>& body) {
    if (sealing.ready && type != 9) {  // protocol 3: type, the nonce (request id), the fields; sealed
        std::vector<uint8_t> msg = {type};
        msg.insert(msg.end(), body.begin(), body.end());
        uint8_t p[1024];
        if (msg.size() + 65 > sizeof p) return;
        std::memcpy(p, "FN2S\x20", 5);
        std::memcpy(p + 5, sealing.pub, 32);
        crypto::Random(p + 37, 12);
        crypto::Seal(sealing.key, p + 37, p, 5, msg.data(), msg.size(), p + 49);
        const int n = int(49 + msg.size() + 16);
        sendto(g.sock, (const char*)p, n, 0, (const sockaddr*)&online.server, sizeof online.server);
        return;
    }
    if (type == 9) {  // INFO3: as long as its answer can be (96 bytes)
        std::vector<uint8_t> p = {'F', 'N', '2', 'S', type};
        p.insert(p.end(), body.begin(), body.end());
        p.resize(96, 0);
        sendto(g.sock, (const char*)p.data(), int(p.size()), 0, (const sockaddr*)&online.server, sizeof online.server);
        return;
    }
    // protocol 2: the nonce (the body's first four bytes), the invite code, the rest
    std::vector<uint8_t> p = {'F', 'N', '2', 'S', type};
    p.insert(p.end(), body.begin(), body.begin() + 4);
    for (int k = 0; k < 8; k++) p.push_back(uint8_t(k < int(online.invite.size()) ? online.invite[k] : ' '));
    p.insert(p.end(), body.begin() + 4, body.end());
    sendto(g.sock, (const char*)p.data(), int(p.size()), 0, (const sockaddr*)&online.server, sizeof online.server);
}
void Put32(std::vector<uint8_t>& v, uint32_t x) { for (int k = 0; k < 4; k++) v.push_back(uint8_t(x >> (8 * k))); }
void Put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(uint8_t(x)), v.push_back(uint8_t(x >> 8)); }
uint32_t Get32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
uint16_t Get16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

// this PC's address toward the server (the route's interface) and our port: the local address a joiner on the same
// network as the host reaches it by
void PutLocal(std::vector<uint8_t>& v) {
    in_addr ip{};
    SOCKET t = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (t != INVALID_SOCKET) {
        if (!connect(t, (const sockaddr*)&online.server, sizeof online.server)) {
            sockaddr_in me{};
            socklen_t n = sizeof me;
            if (!getsockname(t, (sockaddr*)&me, &n)) ip = me.sin_addr;
        }
        closesocket(t);
    }
    sockaddr_in bound{};
    socklen_t n = sizeof bound;
    getsockname(g.sock, (sockaddr*)&bound, &n);
    const uint8_t* b = (const uint8_t*)&ip;
    v.insert(v.end(), b, b + 4);
    Put16(v, ntohs(bound.sin_port));
}

// "1.2.3.4" or "1.2.3.4:port" (a name works too)
bool ServerAddress(const std::string& text, sockaddr_in& out) {
    std::string host = text;
    uint16_t port = kServerPort;
    if (const size_t c = text.rfind(':'); c != std::string::npos) {
        host = text.substr(0, c);
        port = uint16_t(std::atoi(text.c_str() + c + 1));
    }
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (host.empty() || !port || getaddrinfo(host.c_str(), nullptr, &hints, &res) || !res) return false;
    out = *(sockaddr_in*)res->ai_addr;
    out.sin_port = htons(port);
    freeaddrinfo(res);
    return true;
}

std::string Hex(const uint8_t* p, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (size_t k = 0; k < n; k++) s += d[p[k] >> 4], s += d[p[k] & 15];
    return s;
}

bool OnlineStart(const std::string& server, const std::string& invite, Online::Stage stage, int role) {
    Init();
    if (g.on) return false;
    std::lock_guard<std::mutex> hold(online_lock);
    online = Online{};
    if (!sealing.made) {
        crypto::KeyPair(sealing.secret, sealing.pub);
        sealing.made = true;
    }
    for (char c : invite)  // as the server keeps it: capitals, no dash
        if (std::isalnum((unsigned char)c)) online.invite += char(std::toupper((unsigned char)c));
    if (!LanSocket(0)) return false;  // (Winsock started too, before the address is looked up)
    online.on = true;
    lan.role = role;
    if (!ServerAddress(server, online.server)) {
        OnlineFail("the address " + server + " is not one this PC can find");
        return true;
    }
    if (stage == Online::kInfo || sealing.server.sin_addr.s_addr != online.server.sin_addr.s_addr ||
        sealing.server.sin_port != online.server.sin_port)
        sealing.ready = false;  // the server's key again first (INFO3)
    online.stage = stage;
    online.nonce = uint32_t(std::chrono::steady_clock::now().time_since_epoch().count()) | 1;
    online.began = std::chrono::steady_clock::now();
    lan.role = role;
    lan.nonce = 0;
    return true;
}

// a message from the server (magic FN2S, type, body)
void OnlineMessage(const uint8_t* p, int n, const sockaddr_in& from) {
    if (!online.on || from.sin_addr.s_addr != online.server.sin_addr.s_addr || from.sin_port != online.server.sin_port) return;
    std::lock_guard<std::mutex> hold(online_lock);
    uint8_t opened[1500];  // a server page can fill a packet (kept under 1400 by the server)
    if (p[4] == 0x21) {  // sealed: opened, then read as the message inside (FN2S, its type, its fields)
        if (!sealing.ready || n < 5 + 12 + 16 + 5 || n - 17 + 4 > int(sizeof opened)) return;
        std::memcpy(opened, "FN2S", 4);
        if (!crypto::Open(sealing.key, p + 5, p, 5, p + 17, size_t(n - 17), opened + 4)) return;
        p = opened, n = n - 17 - 16 + 4;
    }
    const uint8_t type = p[4];
    p += 5, n -= 5;
    if (n < 4 || Get32(p) != online.nonce) return;
    if (type == 10 && n >= 44 && online.stage == Online::kInfo) {  // INFO3_R
        online.players = Get16(p + 6);
        online.flags = p[10];
        const std::string key = Hex(p + 11, 32);
        if (!online.pinned.empty() && online.pinned != key) {
            OnlineFail("this server's key has changed since you last played on it. If the owner did not tell you so, "
                       "someone may be pretending to be it");
            return;
        }
        const int len = std::min<int>(p[43], n - 44);
        online.name.assign((const char*)p + 44, len);
        online.classic = n > 44 + len ? p[44 + len] : 0;  // the owner's classic loading seconds (older servers: none)
        online.flags2 = n > 45 + len ? p[45 + len] : 1;
        std::memcpy(sealing.server_pub, p + 11, 32);
        sealing.server = online.server;
        sealing.ready = crypto::SharedKey(sealing.key, sealing.secret, sealing.pub, sealing.server_pub);
        if (!sealing.ready) {
            OnlineFail("the server's key is not a usable one");
            return;
        }
        online.stage = Online::kDone;
        LOGR("net: online: the server is \"%s\" (protocol %u, %d players, accounts %d)", online.name.c_str(), Get16(p + 4),
             online.players, online.flags & 1);
    } else if ((type == 0x11 || type == 0x13 || type == 0x16 || type == 0x19 || type == 0x1B || type == 0x25) && online.stage == Online::kAsk) {  // answers
        online.answer.assign(p + 4, p + n);
        online.answered = true;
        online.stage = Online::kDone;
    } else if (type == 2 && n >= 11 && online.stage == Online::kInfo) {  // INFO_R
        online.players = Get16(p + 6);
        const int len = std::min<int>(p[10], n - 11);
        online.name.assign((const char*)p + 11, len);
        online.stage = Online::kDone;
        LOGR("net: online: the server is \"%s\" (protocol %u, %d players)", online.name.c_str(), Get16(p + 4), online.players);
    } else if (type == 4 && n >= 8 && online.stage == Online::kHost) {  // HOSTED
        std::string code((const char*)p + 4, 4);
        if (code != online.code) LOGR("net: online: hosting, code %s", code.c_str());
        online.code = code;
    } else if (type == 6 && n >= 21 && (online.stage == Online::kHost || online.stage == Online::kJoin)) {  // PEER
        online.session = Get32(p + 4);
        for (int k = 0; k < 2; k++) {
            sockaddr_in& a = online.cand[k];
            a = {};
            a.sin_family = AF_INET;
            std::memcpy(&a.sin_addr, p + 9 + 6 * k, 4);
            a.sin_port = htons(Get16(p + 13 + 6 * k));
        }
        lan.nonce = online.session;
        if (p == opened + 5 && n >= 22) online.peer_nick.assign((const char*)p + 22, std::min<int>(p[21], n - 22));
        // the server's rollback setting for this session, after the nickname (older servers send none: off)
        const int flags_at = 22 + (n >= 22 ? p[21] : 0);
        const bool rollback = p == opened + 5 && n > flags_at && (p[flags_at] & 1);
        if (rollback != g_rb_session) {
            rb = Rollback{};
            g_rb_session = rollback;
        }
        // then the server's classic loading hold (seconds, 0 none: the player's own setting; older servers send none)
        const int classic = p == opened + 5 && n > flags_at + 1 ? p[flags_at + 1] : 0;
        fn2::ClassicLoadingOverride(classic ? classic : -1);
        if (classic) LOGR("net: online: the server holds loading screens %d s (classic loading)", classic);
        LOGR("net: online: this session uses %s netcode", RbOn() ? "rollback" : "lockstep");
        online.stage = Online::kPunch;
        online.punch_began = std::chrono::steady_clock::now();
        online.last = {};
        char a[64] = {}, b[64] = {};
        inet_ntop(AF_INET, &online.cand[0].sin_addr, a, sizeof a);
        inet_ntop(AF_INET, &online.cand[1].sin_addr, b, sizeof b);
        LOGR("net: online: paired (session %08X): the other player at %s:%u, locally %s:%u", online.session, a,
             ntohs(online.cand[0].sin_port), b, ntohs(online.cand[1].sin_port));
    } else if (type == 7 && n >= 5) {  // ERROR
        const uint8_t why = p[4];
        online.invite_refused = why == 5;
        OnlineFail(why == 6   ? "the server wants you to sign in again"
                   : why == 5 ? "the server did not accept the invite code"
                   : why == 1 ? "no fight is waiting with that code"
                   : why == 2 ? "the host plays another version of the game"
                   : why == 3 ? "the server is full"
                              : "the server is busy, try again");
    }
}

// HOST's fields: the nonce, the build, our local address; protocol 3 adds the rules (the join list says them)
// HOST's and JOIN's flag 2: this game can rewind, so the server may pair it for rollback (the Mac cannot yet)
#ifdef _WIN32
constexpr uint8_t kCanRollback = 2;
#else
constexpr uint8_t kCanRollback = 0;
#endif
std::vector<uint8_t> HostBody() {
    std::vector<uint8_t> b;
    Put32(b, online.nonce), Put32(b, kLanVersion), PutLocal(b);
    if (sealing.ready) {
        const size_t n = std::min<size_t>(online.rules.size(), 120);
        b.push_back(uint8_t(n));
        b.insert(b.end(), online.rules.begin(), online.rules.begin() + n);
        b.push_back((online.priv ? 1 : 0) | kCanRollback);  // flags (a server before private fights ignores the byte)
    }
    return b;
}

// each menu frame before a session: the server asked again, punches sent; true: nothing else this frame
bool OnlineTick(std::chrono::steady_clock::time_point now) {
    if (!online.on) return false;
    std::lock_guard<std::mutex> hold(online_lock);
    const auto since = [&](auto t) { return std::chrono::duration_cast<std::chrono::milliseconds>(now - t).count(); };
    switch (online.stage) {
    case Online::kInfo:
        if (since(online.began) > 6000) {
            OnlineFail("the server did not answer. It may be down, or run an older version of the server");
        } else if (since(online.last) >= 500) {
            online.last = now;
            std::vector<uint8_t> b;
            Put32(b, online.nonce);
            ServerSend(9, b);  // INFO3
        }
        break;
    case Online::kAsk:
        if (since(online.began) > 20000) {  // (an email can take the server a few seconds to send)
            OnlineFail("the server did not answer");
        } else if (since(online.last) >= 1000) {
            online.last = now;
            std::vector<uint8_t> b;
            Put32(b, online.nonce);
            b.insert(b.end(), online.ask_fields.begin(), online.ask_fields.end());
            ServerSend(online.ask_type, b);  // the same request id each time: the server answers it once
        }
        break;
    case Online::kHost:
        if (online.code.empty() && since(online.began) > 6000) {
            OnlineFail("the server did not answer");
        } else if (since(online.last) >= (online.code.empty() ? 500 : 1000)) {
            online.last = now;
            ServerSend(3, HostBody());
        }
        break;
    case Online::kJoin:
        if (since(online.began) > 6000) {
            OnlineFail("the server did not answer");
        } else if (since(online.last) >= 500) {
            online.last = now;
            std::vector<uint8_t> b;
            Put32(b, online.nonce), Put32(b, kLanVersion);
            for (int k = 0; k < 4; k++) b.push_back(uint8_t(k < int(online.code.size()) ? online.code[k] : ' '));
            PutLocal(b);
            if (sealing.ready) b.push_back(kCanRollback);  // flags: 2 this game can rewind (a rollback session)
            ServerSend(5, b);
        }
        break;
    case Online::kPunch:
        if (since(online.punch_began) > 15000) {
            OnlineFail("could not reach the other player");
        } else if (since(online.last) >= 200) {
            online.last = now;
            // the joiner calls; the host punches (kind 3, which nobody takes), so its router lets the joiner's in
            // FN2_ONLINE_RELAY=1 (a test): no direct calls, the relay only
            static const bool relay_only = std::getenv("FN2_ONLINE_RELAY") && *std::getenv("FN2_ONLINE_RELAY") == '1';
            const uint32_t kind = lan.role == 2 ? 1 : 3;
            for (const auto& c : online.cand)
                if (c.sin_port && c.sin_addr.s_addr && !relay_only) LanSend(kind, online.session, c);
            if (lan.role == 2 && (relay_only || since(online.punch_began) > 2000)) LanSend(1, online.session, online.server);  // relay
            if (lan.role == 1) {  // the server's answer again, should our PEER have been lost (and the lobby kept)
                if (since(online.punch_began) < 3000) ServerSend(3, HostBody());
            }
        }
        break;
    default:
        break;
    }
    return online.stage == Online::kFailed || online.stage == Online::kDone;
}

void OnlineLinked(const sockaddr_in& path) {
    if (!online.on) return;
    std::lock_guard<std::mutex> hold(online_lock);
    online.relayed = path.sin_addr.s_addr == online.server.sin_addr.s_addr && path.sin_port == online.server.sin_port;
    online.stage = Online::kDone;
    online.on = false;
    LOGR("net: online: linked %s", online.relayed ? "through the server (relay)" : "directly");
}
}  // namespace

// role 3: asking. key: the server's key as saved with it (hex), empty the first time; OnlineServerKey: as it came
bool OnlineInfo(const std::string& server, const std::string& key) {
    if (!OnlineStart(server, "", Online::kInfo, 3)) return false;
    std::lock_guard<std::mutex> hold(online_lock);
    online.pinned = key;
    return true;
}
int OnlineFlags() {
    std::lock_guard<std::mutex> hold(online_lock);
    return online.flags;
}
int OnlineClassic() {
    std::lock_guard<std::mutex> hold(online_lock);
    return online.classic;
}
int OnlineFlags2() {
    std::lock_guard<std::mutex> hold(online_lock);
    return online.flags2;
}
// text onto the clipboard (an FN code an admin passes on); false where there is no clipboard to use
bool CopyText(const std::string& text) {
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (n <= 0 || !OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, size_t(n) * sizeof(wchar_t));
    bool ok = false;
    if (mem) {
        MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, (wchar_t*)GlobalLock(mem), n);
        GlobalUnlock(mem);
        ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
        if (!ok) GlobalFree(mem);
    }
    CloseClipboard();
    return ok;
#elif defined(XBE_SDL_HOST)
    // the Mac: SDL's clipboard, from its main thread (Cocoa's pasteboard belongs to it)
    SDL_RunOnMainThread([](void* p) {
        std::unique_ptr<std::string> t(static_cast<std::string*>(p));
        SDL_SetClipboardText(t->c_str());
    }, new std::string(text), false);
    return true;
#else
    (void)text;
    return false;
#endif
}
// the clipboard's text (Ctrl+V in an entry popup); empty where there is none or no clipboard to use
std::string PasteText() {
#ifdef _WIN32
    std::string out;
    if (!OpenClipboard(nullptr)) return out;
    if (HANDLE mem = GetClipboardData(CF_UNICODETEXT)) {
        if (const wchar_t* w = (const wchar_t*)GlobalLock(mem)) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
            if (n > 1 && n < 4096) {
                out.resize(size_t(n));
                WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
                out.resize(size_t(n - 1));
            }
            GlobalUnlock(mem);
        }
    }
    CloseClipboard();
    return out;
#elif defined(XBE_SDL_HOST)
    std::string out;
    SDL_RunOnMainThread([](void* p) {
        if (char* t = SDL_GetClipboardText()) {
            if (std::strlen(t) < 4096) *static_cast<std::string*>(p) = t;
            SDL_free(t);
        }
    }, &out, true);
    return out;
#else
    return std::string();
#endif
}
std::string OnlineServerKey() {
    std::lock_guard<std::mutex> hold(online_lock);
    return sealing.ready ? Hex(sealing.server_pub, 32) : std::string();
}
// an account request to the server last asked (OnlineInfo first): type and fields (strings: u8 length + UTF-8)
bool OnlineAsk(const std::string& server, uint8_t type, const std::vector<uint8_t>& fields) {
    if (!OnlineStart(server, "", Online::kAsk, 3)) return false;
    std::lock_guard<std::mutex> hold(online_lock);
    if (!sealing.ready) {
        OnlineFail("lost the server's key: try again");
        return true;
    }
    online.ask_type = type, online.ask_fields = fields;
    return true;
}
// 0 waiting, 1 answered (answer: the status byte and the rest), -1 failed (why)
int OnlineAnswer(std::vector<uint8_t>& answer, std::string& why) {
    std::lock_guard<std::mutex> hold(online_lock);
    why = online.error;
    if (online.stage == Online::kFailed) return -1;
    if (!online.answered) return 0;
    answer = online.answer;
    return 1;
}
std::string OnlinePeerNick() {
    std::lock_guard<std::mutex> hold(online_lock);
    return online.peer_nick;
}
// rules: what the join list says about this fight (protocol 3)
bool OnlineHost(const std::string& server, const std::string& rules, bool priv) {
    if (!OnlineStart(server, "", Online::kHost, 1)) return false;
    std::lock_guard<std::mutex> hold(online_lock);
    online.rules = rules;
    online.priv = priv;
    return true;
}
uint32_t OnlineBuild() { return kLanVersion; }
bool OnlineJoin(const std::string& server, const std::string& invite, const std::string& code) {
    if (!OnlineStart(server, invite, Online::kJoin, 2)) return false;
    std::lock_guard<std::mutex> hold(online_lock);
    if (online.stage == Online::kJoin) online.code = code;
    return true;
}
// 0 waiting, 1 done (an INFO answer: name and players), -1 failed (why), -2 the invite code was refused
int OnlineState(std::string& name, int& players, std::string& code, std::string& why) {
    std::lock_guard<std::mutex> hold(online_lock);
    name = online.name, players = online.players, code = online.code, why = online.error;
    if (online.stage == Online::kFailed) return online.invite_refused ? -2 : -1;
    if (online.stage == Online::kDone) return 1;
    return 0;
}
void OnlineStop() {
    {
        std::lock_guard<std::mutex> hold(online_lock);
        if (!online.on) return;
        if (online.stage == Online::kHost || online.stage == Online::kPunch) {
            std::vector<uint8_t> b;
            Put32(b, 0);
            ServerSend(8, b);  // BYE: our lobby goes
        }
        online = Online{};
    }
    if (!g.on) {
        lan.role = 0;
        if (g.sock != INVALID_SOCKET) closesocket(g.sock);
        g.sock = INVALID_SOCKET;
    }
}
bool OnlineRelayed() { return online.relayed; }


bool LanHost(std::string& address) {
    g_rb_session = false;  // a LAN session has no server to set rollback: FN2_NET_ROLLBACK only
    fn2::ClassicLoadingOverride(-1);  // nor a classic loading hold: the player's own
    Init();
    if (g.on) return false;
    if (const char* p = std::getenv("FN2_NET_PORT")) lan.port = uint16_t(std::atoi(p));
    if (!LanSocket(lan.port)) return false;
    lan.role = 1;
    address.clear();
#ifdef _WIN32
    char host[256] = {};
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    if (!gethostname(host, sizeof host) && !getaddrinfo(host, nullptr, &hints, &res)) {
        for (addrinfo* a = res; a; a = a->ai_next) {
            char ip[64] = {};
            inet_ntop(AF_INET, &((sockaddr_in*)a->ai_addr)->sin_addr, ip, sizeof ip);
            if (std::strncmp(ip, "127.", 4)) address += (address.empty() ? "" : ", ") + std::string(ip);
        }
        freeaddrinfo(res);
    }
#else
    // the interfaces that are up (a Mac's host name often resolves to 127.0.0.1 alone)
    ifaddrs* ifs = nullptr;
    if (!getifaddrs(&ifs)) {
        for (ifaddrs* a = ifs; a; a = a->ifa_next) {
            if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK))
                continue;
            char ip[64] = {};
            inet_ntop(AF_INET, &((sockaddr_in*)a->ifa_addr)->sin_addr, ip, sizeof ip);
            address += (address.empty() ? "" : ", ") + std::string(ip);
        }
        freeifaddrs(ifs);
    }
#endif
    LOGR("net: LAN: hosting on UDP port %u (this PC: %s)", lan.port, address.c_str());
    return true;
}

bool LanJoin() {
    g_rb_session = false;  // a LAN session has no server to set rollback: FN2_NET_ROLLBACK only
    fn2::ClassicLoadingOverride(-1);  // nor a classic loading hold: the player's own
    Init();
    if (g.on) return false;
    if (const char* p = std::getenv("FN2_NET_PORT")) lan.port = uint16_t(std::atoi(p));
    if (!LanSocket(0)) return false;
    lan.role = 2;
    lan.nonce = uint32_t(std::chrono::steady_clock::now().time_since_epoch().count()) | 1;
    lan.join_to = {};
    // the host's address or name, for networks the search does not cross (Tailscale, another subnet): FN2_NET_JOIN,
    // else the first word of lan-join.txt beside the game
    std::string join;
    if (const char* j = std::getenv("FN2_NET_JOIN")) join = j;
    if (join.empty()) {
        std::ifstream f(app::ExeDir() / "lan-join.txt");
        f >> join;
    }
    if (!join.empty()) {
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if (!getaddrinfo(join.c_str(), nullptr, &hints, &res) && res) {
            lan.join_to = *(sockaddr_in*)res->ai_addr;
            lan.join_to.sin_port = htons(lan.port);
            char ip[64] = {};
            inet_ntop(AF_INET, &lan.join_to.sin_addr, ip, sizeof ip);
            LOGR("net: LAN: also calling %s (%s)", join.c_str(), ip);
        } else {
            LOGR("net: LAN: the host address %s could not be found", join.c_str());
        }
        if (res) freeaddrinfo(res);
    }
    lan.last = {};
    LOGR("net: LAN: looking for a host on UDP port %u", lan.port);
    return true;
}

void LanCancel() {
    if (g.on || !lan.role) return;
    lan.role = 0;
    if (g.sock != INVALID_SOCKET) closesocket(g.sock);
    g.sock = INVALID_SOCKET;
    LOGR("net: LAN: cancelled");
}

bool LanLinked() { return g.on && g.lan; }
bool VoiceLive() { return g.on && g.lan; }  // voice.cpp: voice chat runs while a session is on

// screens.cpp: FeInitScreen (a menu screen came up)
void ScreenChanged() {
    if (!g.on) return;
    g.screen_edge = true;
    // back on the title menu: the LAN session is over (both sides reach it on the same frame). The host came to
    // controller select from its rules screen, so a back out of the pre-fight screens takes it there on the frame the
    // joiner reaches the title: the session ends for it too, and it goes on to the title
    const std::string screen = Screen();
    const bool rules = screen == "SETTINGS" && g.side == 0;
    if (g.lan && rules && !g.ending) {
        LOGR("net: LAN: the host is back on its rules screen at epoch %u frame %u: the session ends when the joiner does",
             g.epoch, g.frame);
        g.ending = true;
        g.ending_at = std::chrono::steady_clock::now();
        return;
    }
    if (g.lan && screen == "MAINMENU") {
        LOGR("net: LAN: back on the title menu at epoch %u frame %u, the session ends", g.epoch, g.frame);
        g.ending = false;
        g.on = g.lan = g.lan_enter = g.lan_hold = false;
        fn2::ClassicLoadingOverride(-1);
        if (g.sock != INVALID_SOCKET) closesocket(g.sock);
        g.sock = INVALID_SOCKET;
        ::Speak(fn2::OnlineSessionOver() ? "Back to the lobby." : "LAN session ended.");
    }
}

// the screen reader's question: was the last menu press the other player's? Boxer select is said either way (who
// picks whom)
bool RemoteMenuPress() {
    if (!g.on || !g.lan) return false;
    const auto other = g.pressed[1 - g.side];
    if (other <= g.pressed[g.side] || std::chrono::steady_clock::now() - other > std::chrono::milliseconds(1500))
        return false;
    const std::string screen = Screen();
    return screen != "SELECTBOXER" && screen != "SELECTCORNER";
}

// a session's first frame (menus' pad update, both sides): the popup closed and Play Now's controller select, through
// the game's own call of ActionScript by name (0x19EDF0, cdecl: name, 0, object path or 0, count, string arguments)
void LanEnter(X86Context& ctx) {
    if (!g.lan_enter) return;
    g.lan_enter = false;
    static uint32_t buf = 0;
    if (!buf) buf = mem::AllocSystem(256);
    auto put = [](uint32_t at, const char* s) {
        std::memcpy(kernel::HostPtr(buf + at), s, std::strlen(s) + 1);
        return buf + at;
    };
    const uint32_t closed = kernel::CallGuest(ctx, 0x19EDF0, {put(0, "close"), 0, put(32, "_root.gStdPopup"), 0});
    fn2::LanRulesApply(ctx);
    fn2::LanRulesStart(ctx);
    LOGR("net: LAN: close -> %X", closed);
    fn2::LanMenuLinked();
    LOGR("net: LAN: the popup closed, to controller select (epoch %u frame %u)", g.epoch, g.frame);
    std::string nick;
    {
        std::lock_guard<std::mutex> hold(online_lock);
        nick = online.peer_nick;  // protocol 3: the other player's nickname
    }
    if (!nick.empty())
        Speak((g.side == 0 ? nick + " joined. You are player one." : "Joined " + nick + "'s fight. You are player two.").c_str());
    else
        Speak(g.side == 0 ? "A player joined. You are player one." : "Joined the fight. You are player two.");
}

// each menu frame while hosting or looking, before a session
void LanPoll() {
    if (!lan.role || g.on || g.sock == INVALID_SOCKET) return;
    const auto now = std::chrono::steady_clock::now();
    if (OnlineTick(now)) return;
    if (lan.role == 2 && !online.on && now - lan.last >= std::chrono::milliseconds(250)) {
        lan.last = now;
        LanSend(1, lan.nonce, LanAddr(INADDR_BROADCAST, lan.port));
        LanSend(1, lan.nonce, LanAddr(INADDR_LOOPBACK, lan.port));
        if (lan.join_to.sin_family) LanSend(1, lan.nonce, lan.join_to);
    }
    uint8_t buf[1500];
    for (;;) {
        sockaddr_in from{};
        socklen_t from_len = sizeof from;
        const int n = recvfrom(g.sock, (char*)buf, sizeof buf, 0, (sockaddr*)&from, &from_len);
        if (n < 0) return;
        if (n >= 5 && !std::memcmp(buf, "FN2S", 4)) {
            OnlineMessage(buf, n, from);
            continue;
        }
        if (n != int(sizeof(LanHello))) continue;
        LanHello h;
        std::memcpy(&h, buf, sizeof h);
        if (h.magic != kLanMagic) continue;
        if (h.version != kLanVersion) {
            LOGR("net: LAN: a copy of another build called (version %u, ours %u)", h.version, kLanVersion);
            continue;
        }
        // online: only the player the server paired us with (its session number), once the server has told us
        if (online.on && (online.stage != Online::kPunch || h.nonce != online.session)) continue;
        if (lan.role == 1 && h.kind == 1) {
            lan.nonce = h.nonce;
            for (int k = 0; k < 3; k++) LanSend(2, h.nonce, from);
            OnlineLinked(from);
            return LanBegin(0, from);
        }
        if (lan.role == 2 && h.kind == 2 && h.nonce == lan.nonce) {
            fn2::LanRulesIn(h.rules);
            OnlineLinked(from);
            return LanBegin(1, from);
        }
    }
}

// a commentary pick's stream 0: the game frame and its count of picks, hashed with the match's seed
uint32_t PickSeed() {
    static uint32_t frame = ~0u, epoch = 0, n = 0;
    if (frame != g.frame || epoch != g.epoch) frame = g.frame, epoch = g.epoch, n = 0;
    uint32_t h = 2166136261u;
    const uint32_t parts[4] = {Seed(), g.epoch, g.frame, n++};
    h = Fnv(h, parts, sizeof parts);
    return h;
}

// a value the game takes from a clock (how far a sound has played...) in the middle of a frame: side 0's, on both
// sides. Side 1 waits for it; side 0 has stepped that far, as side 1 cannot be past side 0's input.
uint32_t Agree(uint32_t mine, const char* what) {
    if (g.shared_frame != g.frame) g.shared_frame = g.frame, g.shared_index = 0;
    const uint32_t index = g.shared_index++;
    if (g.side == 0) {
        g.shared_out.push_back({g.epoch, g.frame, index, mine});
        if (g.shared_out.size() > 4) g.shared_out.pop_front();
        for (int k = 0; k < 3; k++) Send(0, false), Sleep(0);  // out now, and in every packet after
        return mine;
    }
    const std::array<uint32_t, 3> key{g.epoch, g.frame, index};
    const auto start = std::chrono::steady_clock::now();
    auto last_send = start - std::chrono::seconds(1);
    for (;;) {
        Receive();
        auto it = g.shared_in.find(key);
        if (it != g.shared_in.end()) {
            const uint32_t v = it->second;
            g.shared_in.erase(g.shared_in.begin(), g.shared_in.upper_bound(key));
            if (v != mine) LOGR("net: %s at epoch %u frame %u: %d here, %d on side 0, taken", what, g.epoch, g.frame,
                                int32_t(mine), int32_t(v));
            return v;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - start > std::chrono::seconds(5)) {
            LOGR("net: %s at epoch %u frame %u: no word from side 0, ours kept", what, g.epoch, g.frame);
            return mine;
        }
        if (now - last_send >= std::chrono::milliseconds(4)) Send(0, false), last_send = now;
        Sleep(1);
    }
}

void StartWatch();
}  // namespace fn2::net
namespace fn2 { void AllStacks(const char* why); }  // watchdog.cpp
namespace fn2::rb {  // rollback.cpp
void NetRingStart();
void NetRingStop();
bool NetRingOn();
bool NetBoundary(X86Context& ctx, uint32_t frame);
void NetRelease();
bool NetRewind(X86Context& ctx, uint32_t now, uint32_t to);
}  // namespace fn2::rb
namespace fn2::net {
// FN2_NET_ROLLBACK: at each fight pad update, before the frame is stepped. The frame about to run is recorded in the
// ring; if the other side's controller has come for a frame we ran on a guess and differs, back to that frame
void RollbackPoint(X86Context& ctx) {
    if (!RbOn()) return;
    const bool fight = g.fight && kernel::R32(0x37DE1C) != 0 && (!rb.epoch || rb.epoch == g.epoch);
    if (!fight) {
        if (fn2::rb::NetRingOn()) {
            LOGR("net: rollback: the fight's end at epoch %u frame %u: %u rollbacks, %u frames replayed, %u waits",
                 g.epoch, g.frame, rb.rollbacks, rb.replayed, rb.stalls);
            fn2::rb::NetRingStop();
        }
        rb = {};
        return;
    }
    const uint32_t now = g.frame + 1;  // the frame Step is about to run
    // the fight's first frames still load and set up (the renderer's own objects among them): rollback from later
    static const uint32_t from = std::getenv("FN2_NET_RB_FROM") ? std::strtoul(std::getenv("FN2_NET_RB_FROM"), nullptr, 10) : 300;
    if (now < from) return;
    if (!fn2::rb::NetRingOn()) {
        fn2::rb::NetRingStart();
        rb = {};
        rb.ring_from = now;
        rb.epoch = g.epoch;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const bool ok = fn2::rb::NetBoundary(ctx, now);
    const double hold_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (hold_ms > 50) LOGR("net: rollback: frame %u: holding the other threads took %.0f ms", now, hold_ms);
    if (!ok) {
        LOGR("net: rollback: frame %u: the other threads were not all at a wait", now);
        static int told = 0;
        if (told++ < 3) fn2::AllStacks("not at a wait");
    }
    // the guesses the real controller has come for: the right ones dropped, the first wrong one is where we go back to
    Receive();
    uint32_t back = 0;
    for (auto it = rb.guess.begin(); it != rb.guess.end();) {
        auto real = g.theirs.find(Key(g.epoch, it->first));
        if (real == g.theirs.end()) break;  // in order: the later ones have not come either
        if (!SameIn(real->second, it->second)) {
            back = it->first;
            break;
        }
        it = rb.guess.erase(it);
    }
    if (back && !rb.replay_to && back >= rb.ring_from && fn2::rb::NetRewind(ctx, now, back)) {
        rb.rollbacks++;
        rb.replayed += now - back;
        rb.replay_to = now;
        rb.scene_flag = *static_cast<const uint8_t*>(kernel::HostPtr(0x37C903));
        rb.guess.erase(rb.guess.lower_bound(back), rb.guess.end());
        g.my_hash.erase(g.my_hash.lower_bound(Key(g.epoch, back)), g.my_hash.lower_bound(Key(g.epoch + 1, 0)));
        g.frame = back - 1;
    } else if (back && !rb.replay_to) {
        LOGR("net: rollback: frame %u ran on a wrong guess and cannot be gone back to (now %u): the sides will part",
             back, now);
        rb.guess.erase(rb.guess.begin(), rb.guess.upper_bound(back));
    }
    fn2::rb::NetRelease();
}

void FrameStart(int poller) {
    StartWatch();
    static uint32_t calls[3];
    if (calls[poller]++ < 3 || calls[poller] % 1000 == 0)
        LOGR("net: pad update %d call %u on thread %lu (frame %u)", poller, calls[poller], GetCurrentThreadId(), g.frame);
    t_in_frame = true;
    Step(poller);
}
void FrameEnd() { t_in_frame = false; }
void NetRollbackPoint(X86Context& ctx) {
    if (g.on) RollbackPoint(ctx);
}
}  // namespace fn2::net

namespace {
thread_local bool t_side_poll = false;
}

// 0xCD910 (while [0x364CC0] is set: loads and the like) reads the pads to let START or A skip, as often as the wait
// lasts, so a different number of times on each side. Those reads are not frames: both controllers read as nothing
// pressed, and the pad table is put back afterwards, so they leave no trace in the game.
X86_EXTERN_FUNC(__imp__sub_000CD910);
X86_FUNC(sub_000CD910) {
    if (!fn2::net::On()) return __imp__sub_000CD910(ctx, base);
    constexpr uint32_t kPads = 0x39CE80, kSize = 0x90 * 4 + 0x20;
    uint8_t saved[kSize];
    std::memcpy(saved, kernel::HostPtr(kPads), kSize);
    t_side_poll = true;
    __imp__sub_000CD910(ctx, base);
    t_side_poll = false;
    std::memcpy(kernel::HostPtr(kPads), saved, kSize);
}

namespace fn2::rb { void FightFrame(X86Context& ctx, int poller); bool FrameClock(); }  // rollback.cpp (research)
X86_EXTERN_FUNC(__imp__sub_000935A0);
X86_FUNC(sub_000935A0) {
    if (t_side_poll) return __imp__sub_000935A0(ctx, base);
    fn2::rb::FightFrame(ctx, 1);
    if (!fn2::net::On()) {
        fn2::net::LanPoll();
        fn2::LanRulesTick(ctx);
        return __imp__sub_000935A0(ctx, base);
    }
    fn2::net::NetRollbackPoint(ctx);
    fn2::net::FrameStart(1);
    fn2::net::LanEnter(ctx);
    __imp__sub_000935A0(ctx, base);
    fn2::net::FrameEnd();
}

X86_EXTERN_FUNC(__imp__sub_00231940);
X86_FUNC(sub_00231940) {
    fn2::rb::FightFrame(ctx, 2);
    if (!fn2::net::On()) return __imp__sub_00231940(ctx, base);
    fn2::net::NetRollbackPoint(ctx);
    fn2::net::FrameStart(2);
    __imp__sub_00231940(ctx, base);
    fn2::net::FrameEnd();
}

namespace {
thread_local bool t_seeding = false;
}
X86_EXTERN_FUNC(__imp__sub_00169720);
X86_FUNC(sub_00169720) {
    t_seeding = true;
    __imp__sub_00169720(ctx, base);
    t_seeding = false;
}

X86_EXTERN_FUNC(__imp__sub_00247A79);
X86_FUNC(sub_00247A79) {
    const uint32_t out = kernel::R32(ctx.esp + 8);
    __imp__sub_00247A79(ctx, base);
    if (t_seeding)
        if (const uint32_t seed = fn2::net::Seed()) kernel::W32(out, seed);
}

X86_EXTERN_FUNC(__imp__sub_00167F90);
X86_FUNC(sub_00167F90) {
    if (fn2::net::On()) fn2::net::NoteStack(kernel::R32(ctx.esp), ctx.esp), fn2::net::NoteDraw(0x167F90, kernel::R32(ctx.esp));
    __imp__sub_00167F90(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_00167FB0);
X86_FUNC(sub_00167FB0) {
    if (fn2::net::On()) fn2::net::NoteStack(kernel::R32(ctx.esp), ctx.esp), fn2::net::NoteDraw(0x167FB0, kernel::R32(ctx.esp));
    __imp__sub_00167FB0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_00167FF0);
X86_FUNC(sub_00167FF0) {
    if (fn2::net::On()) fn2::net::NoteStack(kernel::R32(ctx.esp), ctx.esp), fn2::net::NoteDraw(0x167FF0, kernel::R32(ctx.esp));
    __imp__sub_00167FF0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_00168010);
X86_FUNC(sub_00168010) {
    if (fn2::net::On()) fn2::net::NoteStack(kernel::R32(ctx.esp), ctx.esp), fn2::net::NoteDraw(0x168010, kernel::R32(ctx.esp));
    __imp__sub_00168010(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_00168050);
X86_FUNC(sub_00168050) {
    if (fn2::net::On()) fn2::net::NoteStack(kernel::R32(ctx.esp), ctx.esp), fn2::net::NoteDraw(0x168050, kernel::R32(ctx.esp));
    __imp__sub_00168050(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_00168080);
X86_FUNC(sub_00168080) {
    if (fn2::net::On()) fn2::net::NoteStack(kernel::R32(ctx.esp), ctx.esp), fn2::net::NoteDraw(0x168080, kernel::R32(ctx.esp));
    __imp__sub_00168080(ctx, base);
}

// the game's clock thread (started by 0x2347F0 at 100 Hz): it waits for each tick, adds one to the tick counts
// 0x39D270 and 0x39D274 and calls the table at 0x39D24C (empty in this game). In a net game it only waits: Step counts
// the ticks, per frame.
X86_EXTERN_FUNC(__imp__sub_002346C0);
// (A session can begin later, from the title menu: the thread checks at each tick.)
X86_FUNC(sub_002346C0) {
    bool said = false;
    kernel::CallGuest(ctx, 0x234C50, {0x39D2AC});
    while (kernel::R32(0x39D2BC)) {
        if (!fn2::net::On() && !fn2::rb::FrameClock()) {
            kernel::W32(0x39D270, kernel::R32(0x39D270) + 1);
            kernel::W32(0x39D274, kernel::R32(0x39D274) + 1);
            for (uint32_t at = 0x39D24C; at < 0x39D26C; at += 4)
                if (const uint32_t fn = kernel::R32(at)) kernel::CallGuest(ctx, fn, {});
        } else if (!said) {
            LOGR("net: the game's clock counts frames, not time");
            said = true;
        }
        kernel::CallGuest(ctx, 0x234C50, {0x39D2AC});
    }
    kernel::W32(0x39D26C, 0);
}

// FN2_NET_TRACE: the fight's two state words (+0xD38, +0xD3C of 0x1659B0's object) that 0x163CF0 waits on to be -1
namespace fn2::net {
void NoteState(const char* which, uint32_t v, uint32_t ret);
}
X86_EXTERN_FUNC(__imp__sub_00163B70);
X86_FUNC(sub_00163B70) {
    if (fn2::net::On()) fn2::net::NoteState("D38", kernel::R32(ctx.esp + 4), kernel::R32(ctx.esp));
    __imp__sub_00163B70(ctx, base);
}
X86_EXTERN_FUNC(__imp__sub_00163BB0);
X86_FUNC(sub_00163BB0) {
    if (fn2::net::On()) fn2::net::NoteState("D3C", kernel::R32(ctx.esp + 4), kernel::R32(ctx.esp));
    __imp__sub_00163BB0(ctx, base);
}

#ifdef _WIN32
// FN2_NET_WATCH=guest address (hex): a hardware write watch on it, on the thread of the first net frame; each new
// host code address that writes it is logged with its function's name (dbghelp, from the pdb). A tracing aid.
#include <dbghelp.h>
#include <set>
#include <thread>
namespace fn2::net {
namespace {
std::set<uint64_t> g_watch_seen;
std::mutex g_watch_lock;
// the code DLL's export (every __imp__sub_) at or below a host address
std::string NearestExport(uint64_t rip) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)rip, &m))
        return "?";
    auto* b = (const uint8_t*)m;
    auto* nt = (const IMAGE_NT_HEADERS*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress) return "no exports";
    auto* ex = (const IMAGE_EXPORT_DIRECTORY*)(b + dir.VirtualAddress);
    auto* names = (const DWORD*)(b + ex->AddressOfNames);
    auto* ords = (const WORD*)(b + ex->AddressOfNameOrdinals);
    auto* funcs = (const DWORD*)(b + ex->AddressOfFunctions);
    const uint64_t rva = rip - uint64_t(uintptr_t(b));
    DWORD best = 0;
    const char* name = "?";
    for (DWORD i = 0; i < ex->NumberOfNames; i++) {
        const DWORD f = funcs[ords[i]];
        if (f <= rva && f > best) best = f, name = (const char*)(b + names[i]);
    }
    char out[160];
    std::snprintf(out, sizeof out, "%s+%llX", name, (unsigned long long)(rva - best));
    return out;
}

LONG CALLBACK WatchHandler(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || !(e->ContextRecord->Dr6 & 1))
        return EXCEPTION_CONTINUE_SEARCH;
    e->ContextRecord->Dr6 = 0;
    const uint64_t rip = e->ContextRecord->Rip;
    std::lock_guard<std::mutex> lock(g_watch_lock);
    if (g_watch_seen.insert(rip).second && g_watch_seen.size() < 40) {
        LOGR("net: watch: written by %s (frame %u)", NearestExport(rip).c_str(), g.frame);
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}
}  // namespace

void StartWatch() {
    static bool done = false;
    if (done) return;
    done = true;
    const char* w = std::getenv("FN2_NET_WATCH");
    if (!w || !*w) return;
    const uint64_t host = uint64_t(uintptr_t(kernel::HostPtr(uint32_t(std::strtoul(w, nullptr, 16)))));
    AddVectoredExceptionHandler(1, WatchHandler);
    HANDLE me = nullptr;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &me, 0, FALSE, DUPLICATE_SAME_ACCESS);
    std::thread([me, host] {
        SuspendThread(me);
        CONTEXT c{};
        c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        GetThreadContext(me, &c);
        c.Dr0 = host;
        c.Dr7 = (c.Dr7 & ~0xF0003ull) | 1 | (1ull << 16) | (3ull << 18);  // local, on write, 4 bytes
        SetThreadContext(me, &c);
        ResumeThread(me);
        CloseHandle(me);
        LOGR("net: watching writes to host %llX", (unsigned long long)host);
    }).join();
}
}  // namespace fn2::net
#else
namespace fn2::net {
void StartWatch() {}  // FN2_NET_WATCH: hardware write watches, Windows only (a tracing aid)
}  // namespace fn2::net
#endif

// the fight scene's per-frame update (0x10C4B0, through a pointer): its argument is the time step that 0x122C20 adds
// to the fight clock
namespace fn2::net {
void NoteStep(uint32_t v);
}
X86_EXTERN_FUNC(__imp__sub_0010C4B0);
X86_FUNC(sub_0010C4B0) {
    if (fn2::net::On()) fn2::net::NoteStep(kernel::R32(ctx.esp + 4));
    __imp__sub_0010C4B0(ctx, base);
}

// FN2_NET_TRACE: the round flow's state machine (0x2EAF0, this +0x24 and +0x28; it starts the round when +0x28 is 4
// and 0x163CF0 agrees), logged as it changes
namespace fn2::net {
void NoteFlow(uint32_t obj, uint32_t esp);
}
X86_EXTERN_FUNC(__imp__sub_0002EAF0);
X86_FUNC(sub_0002EAF0) {
    const uint32_t obj = ctx.ecx, esp = ctx.esp;
    __imp__sub_0002EAF0(ctx, base);
    if (fn2::net::On()) fn2::net::NoteFlow(obj, esp);
}

namespace fn2::net {
void NoteSceneEnd(uint32_t obj, uint32_t esp);
}
X86_EXTERN_FUNC(__imp__sub_00146560);
X86_FUNC(sub_00146560) {
    if (fn2::net::On()) fn2::net::NoteSceneEnd(ctx.ecx, ctx.esp);
    __imp__sub_00146560(ctx, base);
}

namespace fn2::net {
void NoteScene(uint32_t obj);
}
X86_EXTERN_FUNC(__imp__sub_00148CF0);
X86_FUNC(sub_00148CF0) {
    const uint32_t obj = ctx.ecx;
    __imp__sub_00148CF0(ctx, base);
    if (fn2::net::On()) fn2::net::NoteScene(obj);
}

// 0x148F90 starts a scripted scene's speech event; 0x149150 then moves the scene's end to fit how long the speech has
// left (0x169EF0, 0x193060: the sound stream's position, a clock), unless its mode (+0x24) is 1. The US game's online
// mode sets it to 1 (0x150860 there, game modes 6 and 7), so its corner scenes run to their script: the same here.
namespace fn2::net {
uint32_t Agree(uint32_t mine, const char* what);
}
X86_EXTERN_FUNC(__imp__sub_00148F90);
X86_FUNC(sub_00148F90) {
    const uint32_t obj = ctx.ecx;
    __imp__sub_00148F90(ctx, base);
    if (fn2::net::On()) kernel::W32(obj + 0x24, 1);
}

// 0x109FD0 picks a commentary line, drawing from random stream 0 (0x351FB4), which presentation also draws from on
// each machine's own timing, so the two sides' stream 0 differ and so would their lines. In a net game each pick
// draws from a stream 0 made from the game frame it happens on (and how many picks before it in that frame), the same
// on both sides, and the real stream 0 is put back after.
namespace fn2::net {
uint32_t PickSeed();
}
X86_EXTERN_FUNC(__imp__sub_00109FD0);
X86_FUNC(sub_00109FD0) {
    if (!fn2::net::On()) return __imp__sub_00109FD0(ctx, base);
    const uint32_t saved = kernel::R32(0x351FB4);
    kernel::W32(0x351FB4, fn2::net::PickSeed());
    __imp__sub_00109FD0(ctx, base);
    kernel::W32(0x351FB4, saved);
}

// 0x1102C0 draws the scene from the fight's presentation logic (0x13B810, at some moments of a fight) rather than from
// the draw task: in a rollback's replay, where nothing is drawn, it is left out too (a rewound frame's drawing state
// and the renderer's own no longer agree there, and a target set then freed a surface twice)
namespace fn2::net {
bool RbReplaying() { return RbOn() && rb.replay_to != 0 && g.frame < rb.replay_to; }
}
X86_EXTERN_FUNC(__imp__sub_001102C0);
X86_FUNC(sub_001102C0) {
    static const bool skip = std::getenv("FN2_NET_RB_SKIPDRAW") != nullptr;
    if (skip && fn2::net::On() && fn2::net::RbReplaying()) {
        static int said = 0;
        if (said++ < 20) LOGR("net: rollback: the presentation's scene draw (0x1102C0) left out of a replayed frame");
        ctx.esp += 4;  // ret (cdecl: the caller pops its argument)
        return;
    }
    __imp__sub_001102C0(ctx, base);
}
