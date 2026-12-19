// Rollback netcode, research (step 1): what a fight frame writes, and who writes it.
// FN2_RB_SURVEY=1, in any fight (no net game needed): at the fight's pad update (0x231940, one call a frame), every
// 250 frames:
//  - frame F: a copy of every guest page (user range and the console's memory past the kernel's megabyte);
//  - frame F+1: the pages that changed over the frame (all threads), then the game thread waits 60 ms and the pages
//    that change meanwhile are the other threads' (streaming, sound, the clock); both logged, with their overlap and
//    the background pages as ranges.
//  - the host stack pointer and the guest esp at the hook each frame: the same every frame means a rewind can return to
//    this point by restoring memory and the registers alone.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <bitset>
#include <unordered_map>

#include <chrono>
#include <thread>

#include "core/log.h"
#include "kernel/memory.h"
#include "kernel/kernel.h"
#include "cpu/x86_context.h"

namespace fn2 { void RbStacks(const char* where); std::string GameStack(); }  // watchdog.cpp
namespace fn2::rb {
void WhoFrame(uint32_t frame);  // rbwho.cpp
bool WhoActive();
void WhoBegin();
void RingStart(size_t frames);  // rbring.cpp
void RingStop();
size_t RingBoundary();
size_t RingRewind(size_t n);
void WhoEnd(std::vector<uint32_t>& keep, uint32_t lo, uint32_t hi, std::vector<uint32_t>* host_pages = nullptr);
namespace {

bool On() {
    static const bool on = std::getenv("FN2_RB_SURVEY") != nullptr;
    return on;
}

template <typename F>
void ForEachPage(F f) {
    for (uint32_t va = mem::kUserLow; va < mem::kUserHigh; va += mem::kPage)
        if (mem::IsCommitted(va)) f(va);
    for (uint32_t va = mem::kContiguousBase + mem::kKernelDataSize; va < mem::kContiguousBase + mem::kPhysicalSize;
         va += mem::kPage)
        f(va);
}

struct Copy {
    std::vector<uint32_t> va;
    std::vector<uint8_t> bytes;
    void Take() {
        va.clear();
        ForEachPage([&](uint32_t p) { va.push_back(p); });
        bytes.resize(va.size() * mem::kPage);
        for (size_t i = 0; i < va.size(); i++) std::memcpy(&bytes[i * mem::kPage], kernel::HostPtr(va[i]), mem::kPage);
    }
    // the pages that differ now; the copy is brought up to date
    std::vector<uint32_t> Changed() {
        std::vector<uint32_t> out;
        for (size_t i = 0; i < va.size(); i++) {
            uint8_t* now = static_cast<uint8_t*>(kernel::HostPtr(va[i]));
            uint8_t* was = &bytes[i * mem::kPage];
            if (std::memcmp(now, was, mem::kPage)) out.push_back(va[i]), std::memcpy(was, now, mem::kPage);
        }
        return out;
    }
};

std::string Ranges(const std::vector<uint32_t>& pages) {
    std::string s;
    size_t i = 0;
    int n = 0;
    while (i < pages.size() && n < 40) {
        size_t j = i;
        while (j + 1 < pages.size() && pages[j + 1] == pages[j] + mem::kPage) j++;
        char b[48];
        std::snprintf(b, sizeof b, "%s%08X+%X", s.empty() ? "" : " ", pages[i], unsigned((j - i + 1) * mem::kPage));
        s += b;
        i = j + 1;
        n++;
    }
    if (i < pages.size()) s += " ...";
    return s;
}

Copy g_copy;
uint32_t g_frame = 0;

}  // namespace

// Step 2 (FN2_RB_TEST=1): the clock counts frames (two ticks each, as in a net game); in a fight, every 300 frames:
// learn the pages other threads write (60 ms wait), save everything at frame F, run 8 frames keeping a hash of every
// page at each, then put the saved state back (pages that differ, other threads' pages left alone) with the
// registers, so the game runs frames F+1..F+8 again; each replayed frame's pages are compared with the first run's.
namespace {
bool Test2On() {
    static const bool on = std::getenv("FN2_RB_TEST2") != nullptr;
    return on;
}
bool TestOn() {
    static const bool on = std::getenv("FN2_RB_TEST") != nullptr || Test2On();
    return on;
}
constexpr uint32_t kSpan = 8;
uint64_t PageHash(const void* p) {
    const uint64_t* w = static_cast<const uint64_t*>(p);
    uint64_t h = 0x9E3779B97F4A7C15ull;
    for (int i = 0; i < 512; i++) h = (h ^ w[i]) * 0x100000001B3ull + (h >> 29);
    return h;
}
struct Test {
    Copy probe, saved;
    std::unordered_map<uint32_t, std::bitset<1024>> bgw;  // words other threads were seen writing, by page
    X86Context regs{};
    std::vector<std::vector<uint64_t>> first;  // [frame - F][page]
    std::vector<uint32_t> first_regs[kSpan + 1];
    uint32_t base = 0;   // F (in g_frame terms) of the cycle under way
    bool replay = false;
    int runs = 0, matched = 0;
} t;
// a page's hash leaving out the words other threads write
uint64_t MaskedHash(uint32_t va) {
    auto it = t.bgw.find(va);
    if (it == t.bgw.end()) return PageHash(kernel::HostPtr(va));
    alignas(8) uint32_t w[1024];
    std::memcpy(w, kernel::HostPtr(va), mem::kPage);
    for (int i = 0; i < 1024; i++)
        if (it->second[i]) w[i] = 0;
    return PageHash(w);
}
std::vector<uint64_t> HashAll(const Copy& c) {
    std::vector<uint64_t> h(c.va.size());
    for (size_t i = 0; i < c.va.size(); i++) h[i] = MaskedHash(c.va[i]);
    return h;
}
std::vector<uint32_t> Regs(const X86Context& c) {
    return {c.eax, c.ecx, c.edx, c.ebx, c.esp, c.ebp, c.esi, c.edi, c.top, c.fcw, c.mxcsr};
}
// the words that change while the game thread waits: other threads' (the copy is brought up to date)
void Probe() {
    t.probe.Changed();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    int pages = 0, words = 0;
    for (size_t i = 0; i < t.probe.va.size(); i++) {
        const uint32_t* now = static_cast<const uint32_t*>(kernel::HostPtr(t.probe.va[i]));
        uint32_t* was = reinterpret_cast<uint32_t*>(&t.probe.bytes[i * mem::kPage]);
        if (!std::memcmp(now, was, mem::kPage)) continue;
        auto& b = t.bgw[t.probe.va[i]];
        for (int k = 0; k < 1024; k++)
            if (now[k] != was[k]) b.set(k), was[k] = now[k];
        pages++;
    }
    for (auto& [va, b] : t.bgw) words += int(b.count());
    LOGR("rb: test: %d pages changed in 60 ms with the game thread waiting; other threads' words so far %d in %zu pages",
         pages, words, t.bgw.size());
}
void TestFrame(X86Context& ctx, uint32_t frame) {
    const uint32_t k = frame % 300;
    if (!t.replay && (k == 20 || k == 50 || k == 80)) {
        t.probe.Take();
    } else if (!t.replay && (k == 21 || k == 51 || k == 81)) {
        Probe();
    } else if (!t.replay && k == 100) {
        t.saved.Take();
        t.regs = ctx;
        t.base = frame;
        t.first.assign(1, HashAll(t.saved));
        t.first_regs[0] = Regs(ctx);
    } else if (t.base && frame > t.base && frame <= t.base + kSpan) {
        const uint32_t j = frame - t.base;
        std::vector<uint64_t> h = HashAll(t.saved);
        if (!t.replay) {
            t.first.push_back(std::move(h));
            t.first_regs[j] = Regs(ctx);
            if (j == kSpan) {  // rewind to F
                const auto t0 = std::chrono::steady_clock::now();
                int copied = 0;
                int locks = 0;
                for (size_t i = 0; i < t.saved.va.size(); i++) {
                    const uint32_t va = t.saved.va[i];
                    uint8_t* now = static_cast<uint8_t*>(kernel::HostPtr(va));
                    const uint8_t* was = &t.saved.bytes[i * mem::kPage];
                    if (!std::memcmp(now, was, mem::kPage)) continue;
                    copied++;
                    uint32_t* nw = reinterpret_cast<uint32_t*>(now);
                    const uint32_t* ww = reinterpret_cast<const uint32_t*>(was);
                    // words kept as they are: other threads' and every lock and event (a dispatcher header's wait list
                    // points at itself, the host keeps the waiters): their state lives on the host too
                    std::bitset<1024> keep;
                    if (auto it = t.bgw.find(va); it != t.bgw.end()) keep = it->second;
                    for (int w = 0; w + 3 < 1024; w++) {
                        const uint32_t self = va + uint32_t(w) * 4 + 8;
                        if ((nw[w + 2] == self && nw[w + 3] == self) || (ww[w + 2] == self && ww[w + 3] == self)) {
                            for (int k = w; k < std::min(w + 7, 1024); k++) keep.set(k);
                            locks++;
                        }
                    }
                    for (int w = 0; w < 1024; w++)
                        if (!keep[w]) nw[w] = ww[w];
                }
                LOGR("rb: test: %d locks and events left alone", locks);
                void* host = ctx.host;
                const uint32_t th = ctx.thread_handle;
                ctx = t.regs;
                ctx.host = host, ctx.thread_handle = th;
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                LOGR("rb: test: frame %u: rewound %u frames, %d pages put back in %.2f ms", frame, kSpan, copied, ms);
                t.replay = true;
                g_frame = t.base;  // the frames count again from F
            }
        } else {
            int apart = 0, apart_bg = 0;
            std::string where;
            for (size_t i = 0; i < h.size(); i++)
                if (h[i] != t.first[j][i]) {
                    if (t.bgw.count(t.saved.va[i])) apart_bg++;
                    if (apart++ < 12) {
                        char b[16];
                        std::snprintf(b, sizeof b, " %08X", t.saved.va[i]);
                        where += b;
                    }
                }
            const bool regs_same = Regs(ctx) == t.first_regs[j];
            LOGR("rb: test: replayed frame F+%u: %d pages differ from the first run%s (%d of them hold other threads' words)%s", j,
                 apart, where.c_str(), apart_bg, regs_same ? "" : ", registers differ");
            if (j == kSpan) {
                t.runs++;
                t.matched += apart == 0 && regs_same;
                LOGR("rb: test: cycle %d %s (%d of %d matched)", t.runs, apart == 0 && regs_same ? "MATCH" : "APART",
                     t.matched, t.runs);
                t.replay = false;
                t.base = 0;
            }
        }
    }
}

// Step 4 (FN2_RB_TEST2=1): as step 2, but what is put back is chosen by who wrote it (rbwho.cpp's write probe, two
// 3-frame watches a cycle): pages another thread wrote, and pages the game thread wrote from inside the sound engine
// (code kSoundLo..kSoundHi), stay as they are; the rest, the game's own memory, is put back. Sound and streaming carry
// on as if no rewind happened; the replayed frames are compared on the game's own pages only.
constexpr uint32_t kSoundLo = 0x0022C000, kSoundHi = 0x00246000;
// the fight's own state, as the net game checks it (netplay.cpp's StateHash): the random streams the fight draws from,
// the twister, game time, both boxers' fight state, and here all of the match object 0x37FFD0
uint32_t FightHash() {
    uint32_t h = 2166136261u;
    auto fnv = [&](const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    };
    for (uint32_t a : {0x351FB8u, 0x351FBCu, 0x351FC0u, 0x353BC0u, 0x395E9Cu, 0x37DE1Cu, 0x37FE34u}) fnv(kernel::HostPtr(a), 4);
    if (const uint32_t fight = kernel::R32(0x360E4C)) {
        const uint32_t list = kernel::R32(fight + 0x20);
        for (uint32_t i = 0; list && i < 2; i++) {
            const uint32_t b = kernel::R32(fight + 0x44) == 1 ? kernel::R32(list) : kernel::R32(list + i * 4);
            if (b >= 0x10000 && mem::IsCommitted(b + 0x130) && mem::IsCommitted(b + 0x130 + 0x137))
                fnv(kernel::HostPtr(b + 0x130), 0x138);
        }
    }
    fnv(kernel::HostPtr(0x37FFD0), 0xD40);
    return h;
}

struct Test2 {
    Copy saved;
    std::vector<uint32_t> keep;  // sorted
    std::vector<uint32_t> host;  // pages only host threads (GPU, audio) write, sorted: never put back
    std::vector<kernel::Held> held;  // FN2_RB_HOLD: the other guest threads' waits at F
    X86Context regs{};
    std::vector<std::vector<uint64_t>> first;
    std::vector<uint32_t> first_regs[kSpan + 1];
    uint32_t first_fight[kSpan + 1] = {};
    std::vector<std::vector<uint8_t>> first_bytes;  // the first run's F+1 pages, to show what differs
    uint32_t base = 0;
    uint32_t clock[2] = {};  // the frame clock (0x39D270, 0x39D274), whose page the sound thread shares
    bool replay = false;
    int runs = 0, matched = 0;
} t2;
bool Kept(uint32_t va) { return std::binary_search(t2.keep.begin(), t2.keep.end(), va); }
bool HostPage(uint32_t va) { return std::binary_search(t2.host.begin(), t2.host.end(), va); }
// FN2_RB_HOLD=1: every other guest thread held at a kernel wait both when the state is saved and when it is put back,
// at the same waits, so all the guest's memory (theirs too) goes back together; only the host threads' pages stay
// FN2_RB_RING=1 (with FN2_RB_HOLD): the rewind from rbring.cpp's undo logs, checked against the full copy
bool Ring() {
    static const bool on = std::getenv("FN2_RB_RING") != nullptr;
    return on;
}
// FN2_RB_FAST=1: the replayed frames are not drawn (the game's own skip: byte 0x37C901 set, the next run of the draw
// task 0x10C390 clears it and returns), so they run back to back
bool Fast() {
    static const bool on = std::getenv("FN2_RB_FAST") != nullptr;
    return on;
}
std::chrono::steady_clock::time_point g_replay_t0;
// the game's own time between two pad updates (this file's checks left out): the cost of a replayed frame
std::chrono::steady_clock::time_point g_hook_left;
double g_game_ms = 0;
bool Hold() {
    static const bool on = std::getenv("FN2_RB_HOLD") != nullptr;
    return on;
}
std::string HeldText(const std::vector<kernel::Held>& h) {
    std::string s;
    for (auto& x : h) {
        char b[48];
        std::snprintf(b, sizeof b, " %X@%08X>%08X", x.id, x.esp, x.ret);
        s += b;
    }
    return s;
}
std::vector<uint64_t> HashOwn() {
    std::vector<uint64_t> h(t2.saved.va.size());
    for (size_t i = 0; i < h.size(); i++) h[i] = Kept(t2.saved.va[i]) ? 0 : PageHash(kernel::HostPtr(t2.saved.va[i]));
    return h;
}
void Test2Frame(X86Context& ctx, uint32_t frame) {
    const uint32_t k = frame % 300;
    if (!t2.replay && k >= 20 && k < 90 && k % 10 == 0) {
        WhoBegin();
    } else if (!t2.replay && k >= 20 && k < 90 && k % 10 == 3) {
        const size_t was = t2.keep.size();
        WhoEnd(t2.keep, kSoundLo, kSoundHi, &t2.host);
        // the heaps: kept pages closer than kGap pages are one block of the other threads' heap, the gap with them
        constexpr uint32_t kGap = 16;
        std::vector<uint32_t> filled;
        for (size_t i = 0; i < t2.keep.size(); i++) {
            filled.push_back(t2.keep[i]);
            if (i + 1 < t2.keep.size() && t2.keep[i] >= 0x80000000u && t2.keep[i + 1] - t2.keep[i] <= kGap * mem::kPage)
                for (uint32_t p = t2.keep[i] + mem::kPage; p < t2.keep[i + 1]; p += mem::kPage) filled.push_back(p);
        }
        t2.keep.swap(filled);
        LOGR("rb2: watch: %zu pages left alone (%zu new): %s", t2.keep.size(), t2.keep.size() - was, Ranges(t2.keep).c_str());
    } else if (!t2.replay && k == 100) {
        const auto h0 = std::chrono::steady_clock::now();
        if (Hold() && !kernel::HoldOthers(300, t2.held)) {
            LOGR("rb2: frame %u: the other threads are not all at a wait: no save this cycle", frame);
            return;
        }
        t2.saved.Take();
        if (Ring()) RingStart(16);
        if (Hold()) {
            kernel::ReleaseOthers();
            LOGR("rb2: saved at frame %u with %zu threads held (hold, copy, let go: %.2f ms):%s", frame, t2.held.size(),
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - h0).count(),
                 HeldText(t2.held).c_str());
        }
        t2.clock[0] = kernel::R32(0x39D270), t2.clock[1] = kernel::R32(0x39D274);
        t2.regs = ctx;
        t2.base = frame;
        t2.first.assign(1, HashOwn());
        t2.first_regs[0] = Regs(ctx);
    } else if (t2.base && frame > t2.base && frame <= t2.base + kSpan) {
        const uint32_t j = frame - t2.base;
        if (Ring() && !t2.replay && j < kSpan) {  // a frame's start: its log closed, the others held meanwhile
            const auto b0 = std::chrono::steady_clock::now();
            std::vector<kernel::Held> held;
            const bool ok = kernel::HoldOthers(300, held);
            const size_t pages = RingBoundary();
            if (ok) kernel::ReleaseOthers();
            LOGR("rb2: ring: frame F+%u: %zu pages logged over the last frame; hold and close %.2f ms%s", j, pages,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - b0).count(),
                 ok ? "" : " (NOT HELD)");
        }
        std::vector<uint64_t> h = HashOwn();
        if (!t2.replay) {
            if (j == 1) {
                t2.first_bytes.assign(t2.saved.va.size(), {});
                for (size_t i = 0; i < h.size(); i++)
                    if (!Kept(t2.saved.va[i])) {
                        const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(t2.saved.va[i]));
                        t2.first_bytes[i].assign(p, p + mem::kPage);
                    }
            }
            t2.first.push_back(std::move(h));
            t2.first_regs[j] = Regs(ctx);
            t2.first_fight[j] = FightHash();
            if (j == kSpan) {
                const auto t0 = std::chrono::steady_clock::now();
                if (Hold()) {
                    std::vector<kernel::Held> now;
                    bool same = kernel::HoldOthers(300, now);
                    if (same) {
                        auto key = [](std::vector<kernel::Held> v) {
                            std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.id < b.id; });
                            return v;
                        };
                        auto a = key(t2.held), b = key(now);
                        same = a.size() == b.size();
                        for (size_t i = 0; same && i < a.size(); i++)
                            same = a[i].id == b[i].id && a[i].esp == b[i].esp && a[i].ret == b[i].ret;
                        if (!same) {
                            kernel::ReleaseOthers();
                            LOGR("rb2: frame %u: the threads wait elsewhere than at F: no rewind. now:%s", frame,
                                 HeldText(now).c_str());
                        }
                    } else {
                        LOGR("rb2: frame %u: the other threads are not all at a wait: no rewind", frame);
                    }
                    if (!same) {
                        t2.base = 0;
                        return;
                    }
                }
                int copied = 0, locks = 0;
                if (Ring()) {
                    const size_t put = RingRewind(kSpan - 1);
                    RingStop();
                    int apart = 0, apart_words = 0;
                    std::string where;
                    for (size_t i = 0; i < t2.saved.va.size(); i++) {
                        const uint32_t* now = static_cast<const uint32_t*>(kernel::HostPtr(t2.saved.va[i]));
                        const uint32_t* was = reinterpret_cast<const uint32_t*>(&t2.saved.bytes[i * mem::kPage]);
                        if (!std::memcmp(now, was, mem::kPage)) continue;
                        int words = 0;
                        for (int w = 0; w < 1024; w++) words += now[w] != was[w];
                        apart++, apart_words += words;
                        if (apart <= 12) {
                            char b[40];
                            std::snprintf(b, sizeof b, " %08X(%d)", t2.saved.va[i], words);
                            where += b;
                        }
                    }
                    LOGR("rb2: ring: %zu pages put back from the logs; against the copy at F, %d pages (%d words) differ:%s",
                         put, apart, apart_words, where.c_str());
                }
                for (size_t i = 0; i < t2.saved.va.size() && !Ring(); i++) {
                    const uint32_t va = t2.saved.va[i];
                    if (Hold() ? HostPage(va) : Kept(va)) continue;
                    uint8_t* now = static_cast<uint8_t*>(kernel::HostPtr(va));
                    const uint8_t* was = &t2.saved.bytes[i * mem::kPage];
                    if (!std::memcmp(now, was, mem::kPage)) continue;
                    copied++;
                    uint32_t* nw = reinterpret_cast<uint32_t*>(now);
                    const uint32_t* ww = reinterpret_cast<const uint32_t*>(was);
                    std::bitset<1024> keep;
                    for (int w = 0; w + 3 < 1024; w++) {
                        const uint32_t self = va + uint32_t(w) * 4 + 8;
                        if ((nw[w + 2] == self && nw[w + 3] == self) || (ww[w + 2] == self && ww[w + 3] == self)) {
                            for (int q = w; q < std::min(w + 7, 1024); q++) keep.set(q);
                            locks++;
                        }
                    }
                    for (int w = 0; w < 1024; w++)
                        if (!keep[w]) nw[w] = ww[w];
                }
                kernel::W32(0x39D270, t2.clock[0]), kernel::W32(0x39D274, t2.clock[1]);
                void* host = ctx.host;
                const uint32_t th = ctx.thread_handle;
                ctx = t2.regs;
                ctx.host = host, ctx.thread_handle = th;
                if (Hold()) kernel::ReleaseOthers();
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                LOGR("rb2: frame %u: rewound %u frames, %d pages put back in %.2f ms (%d locks left alone)", frame, kSpan,
                     copied, ms, locks);
                t2.replay = true;
                g_frame = t2.base;
                g_replay_t0 = std::chrono::steady_clock::now();
                g_game_ms = 0;
                if (Fast()) *static_cast<uint8_t*>(kernel::HostPtr(0x37C901)) = 1;
            }
        } else {
            int apart = 0;
            std::string where;
            for (size_t i = 0; i < h.size(); i++)
                if (h[i] != t2.first[j][i]) {
                    if (apart++ < 16) {
                        char b[64];
                        int words = 0, firstw = -1;
                        if (j == 1 && !t2.first_bytes[i].empty()) {
                            const uint32_t* a = reinterpret_cast<const uint32_t*>(t2.first_bytes[i].data());
                            const uint32_t* c = static_cast<const uint32_t*>(kernel::HostPtr(t2.saved.va[i]));
                            for (int w = 0; w < 1024; w++)
                                if (a[w] != c[w]) words++, firstw = firstw < 0 ? w : firstw;
                        }
                        if (j == 1)
                            std::snprintf(b, sizeof b, " %08X(%d words from +%X)", t2.saved.va[i], words, firstw * 4);
                        else
                            std::snprintf(b, sizeof b, " %08X", t2.saved.va[i]);
                        where += b;
                    }
                }
            if (j == 1 || j == kSpan) {  // the words that differ, first run -> replay, on the first 6 pages
                int shown = 0;
                for (size_t i = 0; i < h.size() && shown < 6; i++) {
                    if (h[i] == t2.first[j][i] || t2.first_bytes[i].empty() || j != 1) continue;
                    shown++;
                    const uint32_t* a = reinterpret_cast<const uint32_t*>(t2.first_bytes[i].data());
                    const uint32_t* c = static_cast<const uint32_t*>(kernel::HostPtr(t2.saved.va[i]));
                    const uint32_t* f = reinterpret_cast<const uint32_t*>(&t2.saved.bytes[i * mem::kPage]);
                    std::string w;
                    int n = 0;
                    for (int q = 0; q < 1024 && n < 12; q++)
                        if (a[q] != c[q]) {
                            char b[64];
                            std::snprintf(b, sizeof b, " +%03X:%08X(F %08X)->%08X", q * 4, a[q], f[q], c[q]);
                            w += b;
                            n++;
                        }
                    LOGR("rb2:   %08X%s", t2.saved.va[i], w.c_str());
                }
            }
            if (Fast() && j < kSpan) *static_cast<uint8_t*>(kernel::HostPtr(0x37C901)) = 1;
            if (Fast() && (j == 2 || j == 4) && t2.runs == 0)  // what the replay waits on between frames
                for (int ms : {3, 7, 11})
                    std::thread([ms] {
                        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                        LOGR("rb2: game thread %d ms after a replayed frame: %s", ms, GameStack().c_str());
                    }).detach();
            if (j == kSpan)
                LOGR("rb2: %u frames replayed in %.1f ms, the game's own part %.1f ms%s", kSpan,
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_replay_t0).count(),
                     g_game_ms, Fast() ? " (not drawn)" : "");
            const bool regs_same = Regs(ctx) == t2.first_regs[j];
            const bool fight_same = FightHash() == t2.first_fight[j];
            LOGR("rb2: replayed F+%u: fight state %s; %d of the game's pages differ%s%s", j, fight_same ? "SAME" : "DIFFERS",
                 apart, where.c_str(), regs_same ? "" : ", registers differ");
            if (j == kSpan) {
                t2.runs++;
                t2.matched += apart == 0 && regs_same;
                LOGR("rb2: cycle %d %s (%d of %d matched)", t2.runs, apart == 0 && regs_same ? "MATCH" : "APART", t2.matched,
                     t2.runs);
                t2.replay = false;
                t2.base = 0;
            }
        }
    }
}
}  // namespace

// in a fight only: boot and loads wait on the clock with no pad updates running
bool FrameClock() { return TestOn() && kernel::R32(0x37DE1C) != 0; }

// the fight's pad update (netplay.cpp's hooks of 0x935A0 and 0x231940), before the game's own
void FightFrame(X86Context& ctx, int poller) {
    const uint32_t guest_esp = ctx.esp;
    RbStacks(poller == 1 ? "pad update 0x935A0" : "pad update 0x231940");
    if (WhoActive()) {
        static uint32_t who_frame = 0;
        if (kernel::R32(0x37DE1C) != 0 && poller == 1) WhoFrame(++who_frame);
        return;
    }
    if (TestOn()) {
        if (FrameClock()) {
            kernel::W32(0x39D270, kernel::R32(0x39D270) + 2);
            kernel::W32(0x39D274, kernel::R32(0x39D274) + 2);
            if (Test2On()) {
                if (t2.replay) g_game_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_hook_left).count();
                Test2Frame(ctx, ++g_frame);
                g_hook_left = std::chrono::steady_clock::now();
            }
            else TestFrame(ctx, ++g_frame);
        }
        return;
    }
    if (!On()) return;
    static uint32_t calls[3];
    if (calls[poller]++ % 2000 == 0)
        LOGR("rb: pad update %d call %u, game time %u", poller, calls[poller], kernel::R32(0x37DE1C));
    if (kernel::R32(0x37DE1C) == 0) return;  // in a fight only (game time runs)
    g_frame++;
    static uintptr_t host_sp0 = 0;
    static uint32_t esp0 = 0;
    static int moved = 0;
    volatile int here = 0;
    const uintptr_t host_sp = reinterpret_cast<uintptr_t>(&here);
    if (g_frame == 1 || (host_sp != host_sp0 || guest_esp != esp0)) {
        if (moved++ < 20)
            LOGR("rb: frame %u host sp %p guest esp %08X", g_frame, reinterpret_cast<void*>(host_sp), guest_esp);
        host_sp0 = host_sp, esp0 = guest_esp;
    }
    const uint32_t k = g_frame % 250;
    if (k == 100) {
        const auto t0 = std::chrono::steady_clock::now();
        g_copy.Take();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        LOGR("rb: frame %u copy of %zu pages in %.1f ms", g_frame, g_copy.va.size(), ms);
    } else if (k == 101 && !g_copy.va.empty()) {
        const auto t0 = std::chrono::steady_clock::now();
        std::vector<uint32_t> frame = g_copy.Changed();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        std::vector<uint32_t> bg = g_copy.Changed();
        std::vector<uint32_t> both;
        std::set_intersection(frame.begin(), frame.end(), bg.begin(), bg.end(), std::back_inserter(both));
        LOGR("rb: frame %u: %zu pages changed over the frame (compare %.1f ms); %zu changed in 60 ms with the game "
             "thread waiting; %zu in both",
             g_frame, frame.size(), ms, bg.size(), both.size());
        LOGR("rb:   frame pages: %s", Ranges(frame).c_str());
        LOGR("rb:   background pages: %s", Ranges(bg).c_str());
    }
}

}  // namespace fn2::rb
