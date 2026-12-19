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

// The game's audio engine (EA's, guest code 0x22D000 to 0x245000, on its own thread and the game's) keeps going
// forward with the host's sound: the pages its code writes first in a frame are left out of rewinds for good, as a
// host thread's are (a sound played twice beats an engine whose buffers disagree with the mixer's). FN2_RB_KEEP=lo-hi
struct FuncMap {
    uintptr_t host;
    uint32_t guest;
};
std::vector<FuncMap> g_funcs;
uintptr_t g_code_lo = 0, g_code_hi = 0;
uint32_t g_keep_lo = 0, g_keep_hi = 0;  // off: the engine allocates from the game's heap, which rewinds
void LoadFuncs() {
    if (const char* k = std::getenv("FN2_RB_KEEP")) {
        g_keep_lo = std::strtoul(k, nullptr, 16);
        const char* d = std::strchr(k, '-');
        g_keep_hi = d ? std::strtoul(d + 1, nullptr, 16) : 0;
    }
    HMODULE m = GetModuleHandleW(L"FightNight2.dll");
    if (!m) return;
    auto* p = reinterpret_cast<const X86FuncMapping*>(GetProcAddress(m, "X86FuncMappings"));
    if (!p) return;
    for (; p->host; p++) g_funcs.push_back({reinterpret_cast<uintptr_t>(p->host), p->guest});
    std::sort(g_funcs.begin(), g_funcs.end(), [](const FuncMap& a, const FuncMap& b) { return a.host < b.host; });
    g_code_lo = reinterpret_cast<uintptr_t>(m);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(g_code_lo + reinterpret_cast<IMAGE_DOS_HEADER*>(m)->e_lfanew);
    g_code_hi = g_code_lo + nt->OptionalHeader.SizeOfImage;
}
bool KeptCode(uintptr_t rip) {
    if (rip < g_code_lo || rip >= g_code_hi || g_funcs.empty()) return false;
    auto it = std::upper_bound(g_funcs.begin(), g_funcs.end(), rip, [](uintptr_t r, const FuncMap& f) { return r < f.host; });
    if (it == g_funcs.begin()) return false;
    const uint32_t guest = std::prev(it)->guest;
    return guest >= g_keep_lo && guest < g_keep_hi;
}

LONG CALLBACK Handler(EXCEPTION_POINTERS* e) {
    if (!g_running || e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
        e->ExceptionRecord->NumberParameters < 2 || e->ExceptionRecord->ExceptionInformation[0] != 1)
        return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t at = e->ExceptionRecord->ExceptionInformation[1], b = reinterpret_cast<uintptr_t>(g_base);
    if (at < b || at >= b + 0x100000000ull) return EXCEPTION_CONTINUE_SEARCH;
    // a host thread's write (the audio mixer's packet results, a timer's) is logged like the game's: the layers that
    // made it rewind their own state with the memory (FN2_RB_HOSTKEEP=1: left alone for good instead, as before)
    static const bool host_keep = std::getenv("FN2_RB_HOSTKEEP") != nullptr;
    const bool kept = (host_keep && kernel::Current() == nullptr) ||
                      KeptCode(uintptr_t(e->ExceptionRecord->ExceptionAddress));
    return Touch(uint32_t(at - b) & ~0xFFFu, kept) ? EXCEPTION_CONTINUE_EXECUTION
                                                                          : EXCEPTION_CONTINUE_SEARCH;
}

void HostWrites(void* host, size_t size) {
    if (!g_running || !size) return;
    const uintptr_t a = reinterpret_cast<uintptr_t>(host), b = reinterpret_cast<uintptr_t>(g_base);
    if (a < b || a >= b + 0x100000000ull) return;
    const uint32_t lo = uint32_t(a - b) & ~0xFFFu, hi = uint32_t(a - b + size - 1) & ~0xFFFu;
    static int said = 0;
    if (said++ < 300)
        LOGR("rb: a host read into %08X, %zu bytes, on guest thread %X", uint32_t(a - b), size,
             kernel::Current() ? kernel::Current()->id : 0u);
    for (uint32_t va = lo;; va += 4096) {
        Touch(va, std::getenv("FN2_RB_HOSTKEEP") && kernel::Current() == nullptr);
        if (va == hi) break;
    }
}

thread_local bool t_committing = false;  // the ring's own commit (a rewind to a page decommitted since)
// a guest commit leaves its pages read-write: tracked ones closed again, new ones tracked from now (their first
// write logs them, zeros, so a rewind past the commit clears them). Decommitted pages: left untracked
void OnCommit(uint32_t va, uint32_t size, bool committed) {
    if (!g_running || t_committing) return;
    std::lock_guard l(g_lock);
    for (uint64_t p = va; p < uint64_t(va) + size; p += 4096) {
        uint8_t& s = g_state[size_t(p >> 12)];
        if (!committed) {
            if (s == kClean || s == kDirty) s = kUntracked;  // its logs stay; a rewind commits it again
            continue;
        }
        if (s == kUntracked || s == kClean) s = kClean, Close(uint32_t(p));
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
        LoadFuncs();
        AddVectoredExceptionHandler(1, Handler);
        g_installed = true;
    }
    mem::g_host_writes = HostWrites;
    mem::g_on_commit = OnCommit;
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
// a dispatcher header's first word: type (an event 0/1, a mutant 2, a process 3, a queue 4, a semaphore 5, a thread 6,
// a timer 8/9), absolute 0, size in words, inserted 0. An empty list head of the heap's free lists also points at
// itself, but the word before it (another head's back link, an address) does not look like this
bool IsHeader(uint32_t w) {
    const uint32_t type = w & 0xFF, absolute = w >> 8 & 0xFF, size = w >> 16 & 0xFF, inserted = w >> 24;
    return type <= 0x19 && absolute == 0 && inserted == 0 && size >= 3 && (size <= 0x20 || type == 6);
}
std::vector<uint32_t> g_skipped;  // the host pages the last rewind left alone
const std::vector<uint32_t>& RingSkipped() { return g_skipped; }
size_t RingRewind(size_t n) {
    std::lock_guard l(g_lock);
    g_skipped.clear();
    size_t put = 0;
    auto undo = [&](const Frame& f) {
        for (size_t i = f.va.size(); i-- > 0;) {
            const uint32_t va = f.va[i];
            if (g_state[va >> 12] == kHost) {
                g_skipped.push_back(va);
                continue;
            }
            if (!mem::IsCommitted(va)) {  // decommitted since: committed again, as it was then
                t_committing = true;
                mem::Commit(va, 4096);
                t_committing = false;
                g_state[va >> 12] = kClean;
                Close(va);
            }
            uint32_t* now = reinterpret_cast<uint32_t*>(g_base + va);
            const uint32_t* was = reinterpret_cast<const uint32_t*>(&f.bytes[i * 4096]);
            if (g_state[va >> 12] == kClean) Open(va);
            std::bitset<1024> keep;
            for (int w = 0; w + 3 < 1024; w++) {
                const uint32_t self = va + uint32_t(w) * 4 + 8;
                if ((IsHeader(now[w]) && now[w + 2] == self && now[w + 3] == self) ||
                    (IsHeader(was[w]) && was[w + 2] == self && was[w + 3] == self)) {
                    // the header; and a critical section's lock count, recursion and owner after it, when the words
                    // there look like those both then and now (after an event alone is someone else's data)
                    auto cs = [&](const uint32_t* x) {
                        return w + 6 < 1024 && int32_t(x[w + 4]) >= -1 && int32_t(x[w + 4]) < 64 && x[w + 5] < 64;
                    };
                    const int end = cs(now) && cs(was) ? w + 7 : w + 4;
                    for (int q = w; q < std::min(end, 1024); q++) keep.set(q);
                }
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
#else
// elsewhere (the Mac): no page-protection ring yet, so a rollback fight has nothing to rewind
#include <cstddef>
#include <cstdint>
#include <vector>
namespace fn2::rb {
void RingStart(size_t) {}
void RingStop() {}
size_t RingBoundary() { return 0; }
size_t RingFrames() { return 0; }
const std::vector<uint32_t>& RingSkipped() {
    static const std::vector<uint32_t> none;
    return none;
}
size_t RingRewind(size_t) { return 0; }
}  // namespace fn2::rb
#endif
