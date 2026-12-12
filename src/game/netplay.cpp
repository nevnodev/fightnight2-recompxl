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
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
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

#include "core/input.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "xdk/hle.h"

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
// apart by a pass or so
constexpr uint32_t kRngAt[] = {0x351FB4, 0x351FB8, 0x351FBC, 0x351FC0, 0x353BC0, 0x395E9C, 0x37FE34};
constexpr int kRng = 7;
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
    In in[kResend];      // frame - kResend + 1 .. frame
};

uint64_t Key(uint32_t epoch, uint32_t frame) { return uint64_t(epoch) << 32 | frame; }

struct State {
    bool on = false;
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
    std::map<uint32_t, std::array<uint32_t, kRng>> their_rng;  // epoch -> side 0's state as it began
} g;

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
    if (g_after > 0) {
        g_after--;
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
    // the match object (0x37FFD0, 0x1659B0's): its hash and the fields 0x163CF0 waits on
    uint32_t match = 2166136261u;
    if (TraceOn()) match = Fnv(match, kernel::HostPtr(0x37FFD0), 0xD40);
    if (TraceOn())
        Trace("e %u f %u match %08X ce4 %d d38 %d d3c %d f1c %X streams %08X %08X %08X %08X mt %08X %08X time %08X pads %08X", g.epoch, g.frame, match,
              int32_t(kernel::R32(0x37FFD0 + 0xCE4)), int32_t(kernel::R32(0x37FFD0 + 0xD38)),
              int32_t(kernel::R32(0x37FFD0 + 0xD3C)), kernel::R32(0x37FFD0 + 0x1C), kernel::R32(0x351FB4), kernel::R32(0x351FB8), kernel::R32(0x351FBC), kernel::R32(0x351FC0),
              kernel::R32(0x353BC0), kernel::R32(0x395E9C), kernel::R32(0x37DE1C), pads);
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

void Send(uint32_t hash) {
    Packet pk{};
    pk.magic = kMagic;
    pk.epoch = g.epoch;
    pk.frame = g.frame + g.delay;
    pk.prev_closed = g.prev_closed;
    pk.hash_frame = hash ? g.frame : 0;  // 0: no hash yet
    pk.hash = hash;
    std::memcpy(pk.rng, g.my_rng, sizeof pk.rng);
    for (int k = 0; k < kResend; k++) {
        auto it = g.mine.find(pk.frame - (kResend - 1) + k);
        if (it != g.mine.end()) pk.in[k] = it->second;
    }
    sendto(g.sock, (const char*)&pk, sizeof pk, 0, (const sockaddr*)&g.peer, sizeof g.peer);
}

void Receive() {
    Packet pk;
    for (;;) {
        const int n = recvfrom(g.sock, (char*)&pk, sizeof pk, 0, nullptr, nullptr);
        if (n != int(sizeof pk) || pk.magic != kMagic) return;
        if (pk.epoch > 1) g.their_closed[pk.epoch - 1] = pk.prev_closed;
        if (pk.epoch > g.their_epoch) g.their_epoch = pk.epoch, g.their_newest = 0;
        if (pk.epoch == g.their_epoch) g.their_newest = std::max(g.their_newest, pk.frame);
        for (int k = 0; k < kResend; k++) {
            const int64_t f = int64_t(pk.frame) - (kResend - 1) + k;
            if (f >= 1) g.theirs.emplace(Key(pk.epoch, uint32_t(f)), pk.in[k]);
        }
        if (pk.epoch > 1) {
            std::array<uint32_t, kRng> r;
            std::memcpy(r.data(), pk.rng, sizeof pk.rng);
            g.their_rng.emplace(pk.epoch, r);
        }
        if (pk.hash_frame) g.their_hash[Key(pk.epoch, pk.hash_frame)] = pk.hash;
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

// the game's pad update starts a frame; poller 1 the menus', 2 the fight's
void Step(int poller) {
    FlushDraws();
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
    const bool edge = (prev_time == 0) != (time == 0) && g.frames_total > 0;
    prev_time = time;
    if (edge) {
        g.prev_closed = g.frame;
        LOGR("net: epoch %u ends at frame %u (%s), epoch %u starts", g.epoch, g.frame,
             time ? "a fight starts" : "the fight ends", g.epoch + 1);
        g.epoch++;
        g.frame = 0;
        g.mine.clear();
    }
    g.poller = poller;
    g.frame++;
    g.frames_total++;
    // a new epoch (a load just ended): the load drew random numbers on a clock, so side 1 takes side 0's state
    if (g.frame == 1 && g.epoch > 1) {
        if (g.side == 0) {
            for (int k = 0; k < kRng; k++) g.my_rng[k] = kernel::R32(kRngAt[k]);
        } else {
            auto last_note = std::chrono::steady_clock::now();
            auto last_send = last_note - std::chrono::seconds(1);
            while (!g.their_rng.count(g.epoch)) {
                const auto now = std::chrono::steady_clock::now();
                if (now - last_send >= std::chrono::milliseconds(4)) Send(0), last_send = now;
                Receive();
                if (now - last_note >= std::chrono::seconds(5)) {
                    LOGR("net: epoch %u waits for the other side's random state", g.epoch);
                    last_note = now;
                }
                Sleep(1);
            }
            const auto& r = g.their_rng[g.epoch];
            int changed = 0;
            for (int k = 0; k < kRng; k++) changed += kernel::R32(kRngAt[k]) != r[k], kernel::W32(kRngAt[k], r[k]);
            LOGR("net: epoch %u takes the other side's random state (%d of %d differed)", g.epoch, changed, kRng);
        }
        g.desynced = false;
    }
    const uint32_t hash = StateHash();
    // an epoch's first frames still hold the frame before it, which differs: compared from the frame after the delay
    if (g.epoch == 1 || g.frame > uint32_t(g.delay) + 1) g.my_hash[Key(g.epoch, g.frame)] = hash;
    if (g.frame == 1)
        for (uint32_t f = 1; f <= uint32_t(g.delay); f++) g.mine[f] = In{};
    t_capturing = true;
    const input::Pad local = input::Poll(0);
    t_capturing = false;
    g.mine[g.frame + g.delay] = FromPad(local);
    const auto start = std::chrono::steady_clock::now();
    auto last_send = start - std::chrono::seconds(1);
    auto last_note = start;
    In theirs;
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (now - last_send >= std::chrono::milliseconds(4)) {
            Send(hash);
            last_send = now;
        }
        Receive();
        if (TheirInput(theirs)) break;
        if (now - last_note >= std::chrono::seconds(5)) {
            LOGR("net: epoch %u frame %u waits for the other side (they are at epoch %u frame %u)", g.epoch, g.frame,
                 g.their_epoch, g.their_newest);
            last_note = now;
        }
        Sleep(1);
    }
    g.waited_ms += std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    CheckHashes();
    g.cur[g.side] = g.mine[g.frame];
    g.cur[1 - g.side] = theirs;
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
void NoteFlow(uint32_t obj) {
    if (!TraceOn() || !obj) return;
    static uint32_t last[4];
    const uint32_t mgr = kernel::R32(0x37FCC4);
    const uint32_t now[4] = {obj, kernel::R32(obj + 0x24), kernel::R32(obj + 0x28),
                             mgr ? uint32_t(*(const uint8_t*)kernel::HostPtr(mgr + 0x1D6)) : 0xFFu};
    if (std::memcmp(now, last, sizeof now)) {
        LOGR("net: flow %08X state %d sub %d busy %u at e %u f %u", now[0], int32_t(now[1]), int32_t(now[2]), now[3],
              g.epoch, g.frame);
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

void StartWatch();
void FrameStart(int poller) {
    StartWatch();
    static uint32_t calls[3];
    if (calls[poller]++ < 3 || calls[poller] % 1000 == 0)
        LOGR("net: pad update %d call %u on thread %lu (frame %u)", poller, calls[poller], GetCurrentThreadId(), g.frame);
    t_in_frame = true;
    Step(poller);
}
void FrameEnd() { t_in_frame = false; }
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

X86_EXTERN_FUNC(__imp__sub_000935A0);
X86_FUNC(sub_000935A0) {
    if (!fn2::net::On() || t_side_poll) return __imp__sub_000935A0(ctx, base);
    fn2::net::FrameStart(1);
    __imp__sub_000935A0(ctx, base);
    fn2::net::FrameEnd();
}

X86_EXTERN_FUNC(__imp__sub_00231940);
X86_FUNC(sub_00231940) {
    if (!fn2::net::On()) return __imp__sub_00231940(ctx, base);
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
X86_FUNC(sub_002346C0) {
    if (!fn2::net::On()) return __imp__sub_002346C0(ctx, base);
    LOGR("net: the game's clock counts frames, not time");
    do kernel::CallGuest(ctx, 0x234C50, {0x39D2AC});
    while (kernel::R32(0x39D2BC));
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
void NoteFlow(uint32_t obj);
}
X86_EXTERN_FUNC(__imp__sub_0002EAF0);
X86_FUNC(sub_0002EAF0) {
    if (fn2::net::On()) fn2::net::NoteFlow(ctx.ecx);
    __imp__sub_0002EAF0(ctx, base);
}
