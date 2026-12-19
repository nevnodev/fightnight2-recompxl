// Rollback research (step 5): saving every frame cheaply. Each guest page is kept read-only; the first write to a page
// in a frame faults once, and the page's contents from before that write go into the frame's undo log before it is
// opened. At each frame's start (the game thread at the fight's pad update, every other guest thread held at a kernel
// wait) the frame's log is closed and its pages closed again. A rewind of n frames puts the logs back, newest first.
// Pages a host thread writes (the GPU's, the audio mixer's: kernel::Current() is null there) are opened for good and
// never put back: their state lives on the host.
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace fn2::rb {
namespace {

enum : uint8_t { kUntracked = 0, kClean, kDirty, kHost };
std::vector<uint8_t> g_state;  // by guest page number (va >> 12)
uint8_t* g_base = nullptr;
std::mutex g_lock;
bool g_installed = false, g_running = false;

struct Frame {
    std::vector<uint32_t> va;
    std::vector<uint8_t> bytes;
};
std::deque<Frame> g_frames;  // closed frames' logs, oldest first
Frame g_open;                // the frame under way
size_t g_max_frames = 16;

void Close(uint32_t va) {
    DWORD old;
    VirtualProtect(g_base + va, 4096, PAGE_READONLY, &old);
}
void Open(uint32_t va) {
    DWORD old;
    VirtualProtect(g_base + va, 4096, PAGE_READWRITE, &old);
}

// a write to a closed page: its old contents logged (a guest thread's write) or the page let go (a host thread's)
bool Touch(uint32_t va, bool host) {
    std::lock_guard l(g_lock);
    uint8_t& s = g_state[va >> 12];
    if (s == kUntracked) return false;
    if (host) {
        s = kHost;
    } else if (s == kClean) {
        g_open.va.push_back(va);
        const size_t at = g_open.bytes.size();
        g_open.bytes.resize(at + 4096);
        std::memcpy(&g_open.bytes[at], g_base + va, 4096);
        s = kDirty;
    }
    Open(va);
    return true;
}

LONG CALLBACK Handler(EXCEPTION_POINTERS* e) {
    if (!g_running || e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
        e->ExceptionRecord->NumberParameters < 2 || e->ExceptionRecord->ExceptionInformation[0] != 1)
        return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t at = e->ExceptionRecord->ExceptionInformation[1], b = reinterpret_cast<uintptr_t>(g_base);
    if (at < b || at >= b + 0x100000000ull) return EXCEPTION_CONTINUE_SEARCH;
    return Touch(uint32_t(at - b) & ~0xFFFu, kernel::Current() == nullptr) ? EXCEPTION_CONTINUE_EXECUTION
                                                                          : EXCEPTION_CONTINUE_SEARCH;
}

void HostWrites(void* host, size_t size) {
    if (!g_running || !size) return;
    const uintptr_t a = reinterpret_cast<uintptr_t>(host), b = reinterpret_cast<uintptr_t>(g_base);
    if (a < b || a >= b + 0x100000000ull) return;
    const uint32_t lo = uint32_t(a - b) & ~0xFFFu, hi = uint32_t(a - b + size - 1) & ~0xFFFu;
    for (uint32_t va = lo;; va += 4096) {
        Touch(va, kernel::Current() == nullptr);
        if (va == hi) break;
    }
}

// a closed frame's pages closed again (from the game thread, the others held)
void Reclose(const Frame& f) {
    for (uint32_t va : f.va) {
        uint8_t& s = g_state[va >> 12];
        if (s == kDirty) s = kClean, Close(va);
    }
}

}  // namespace

// start: every committed guest page closed
void RingStart(size_t frames) {
    g_base = mem::Base();
    g_max_frames = frames;
    if (!g_installed) {
        g_state.assign(1u << 20, kUntracked);
        AddVectoredExceptionHandler(1, Handler);
        g_installed = true;
    }
    mem::g_host_writes = HostWrites;
    std::lock_guard l(g_lock);
    g_frames.clear();
    g_open = {};
    std::fill(g_state.begin(), g_state.end(), kUntracked);
    auto track = [&](uint32_t va) { g_state[va >> 12] = kClean; };
    for (uint32_t va = mem::kUserLow; va < mem::kUserHigh; va += mem::kPage)
        if (mem::IsCommitted(va)) track(va);
    for (uint32_t va = mem::kContiguousBase + mem::kKernelDataSize; va < mem::kContiguousBase + mem::kPhysicalSize;
         va += mem::kPage)
        track(va);
    g_running = true;
    // closed in runs
    uint32_t run = 0, n = 0;
    for (uint32_t p = 0; p <= g_state.size(); p++) {
        const bool c = p < g_state.size() && g_state[p] == kClean;
        if (c && !n) run = p;
        if (c) n++;
        else if (n) {
            DWORD old;
            VirtualProtect(g_base + (size_t(run) << 12), size_t(n) << 12, PAGE_READONLY, &old);
            n = 0;
        }
    }
}

void RingStop() {
    std::lock_guard l(g_lock);
    g_running = false;
    for (uint32_t p = 0; p < g_state.size(); p++)
        if (g_state[p] == kClean) Open(p << 12);
    g_frames.clear();
    g_open = {};
}

// a frame's start: the frame under way closed into the ring; its pages count
size_t RingBoundary() {
    std::lock_guard l(g_lock);
    Reclose(g_open);
    const size_t pages = g_open.va.size();
    g_frames.push_back(std::move(g_open));
    g_open = {};
    while (g_frames.size() > g_max_frames) g_frames.pop_front();
    return pages;
}

size_t RingFrames() { return g_frames.size(); }

// n closed frames back (n <= RingFrames()), and the frame under way: the memory at that frame's start again. Locks and
// events (a dispatcher header's wait list pointing at itself) are left as they are: the host keeps their waiters.
// Pages a host thread has written since are left alone. Returns the pages put back
size_t RingRewind(size_t n) {
    std::lock_guard l(g_lock);
    size_t put = 0;
    auto undo = [&](const Frame& f) {
        for (size_t i = f.va.size(); i-- > 0;) {
            const uint32_t va = f.va[i];
            if (g_state[va >> 12] == kHost) continue;
            uint32_t* now = reinterpret_cast<uint32_t*>(g_base + va);
            const uint32_t* was = reinterpret_cast<const uint32_t*>(&f.bytes[i * 4096]);
            if (g_state[va >> 12] == kClean) Open(va);
            std::bitset<1024> keep;
            for (int w = 0; w + 3 < 1024; w++) {
                const uint32_t self = va + uint32_t(w) * 4 + 8;
                if ((now[w + 2] == self && now[w + 3] == self) || (was[w + 2] == self && was[w + 3] == self))
                    for (int q = w; q < std::min(w + 7, 1024); q++) keep.set(q);
            }
            for (int w = 0; w < 1024; w++)
                if (!keep[w]) now[w] = was[w];
            g_state[va >> 12] = kDirty;  // closed below
            put++;
        }
    };
    undo(g_open);
    for (size_t k = 0; k < n && !g_frames.empty(); k++) {
        undo(g_frames.back());
        Frame f = std::move(g_frames.back());
        g_frames.pop_back();
        Reclose(f);
    }
    Reclose(g_open);
    g_open = {};
    return put;
}

}  // namespace fn2::rb
#endif
