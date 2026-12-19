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

namespace fn2::rb {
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
bool TestOn() {
    static const bool on = std::getenv("FN2_RB_TEST") != nullptr;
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
}  // namespace

// in a fight only: boot and loads wait on the clock with no pad updates running
bool FrameClock() { return TestOn() && kernel::R32(0x37DE1C) != 0; }

// the fight's pad update (netplay.cpp's hooks of 0x935A0 and 0x231940), before the game's own
void FightFrame(X86Context& ctx, int poller) {
    const uint32_t guest_esp = ctx.esp;
    if (TestOn()) {
        if (FrameClock()) {
            kernel::W32(0x39D270, kernel::R32(0x39D270) + 2);
            kernel::W32(0x39D274, kernel::R32(0x39D274) + 2);
            TestFrame(ctx, ++g_frame);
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
