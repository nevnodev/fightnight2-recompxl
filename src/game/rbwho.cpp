// Rollback research (step 3): who writes each page during a fight frame. FN2_RB_WHO=1, in any fight: at fight frame
// 200 every guest page is made read-only; each write then faults once, is put down to its thread and to the guest
// function whose recompiled code made it (the nearest X86FuncMappings entry at or below the faulting host address),
// the page is opened for one instruction (the trap flag) and closed again, until it has been seen 200 times. At frame
// 202 everything is opened and the findings logged: for each writer (thread, function) its pages and writes; then
// each page's writers, so the game thread's pages that no other thread touches (what a rewind can put back) and the
// shared ones (what it must leave alone) can be told apart.
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "cpu/x86_context.h"

namespace fn2::rb {
namespace {

bool WhoOn() {
    static const bool on = std::getenv("FN2_RB_WHO") != nullptr;
    return on;
}

struct Map {
    uintptr_t host;
    uint32_t guest;
};
std::vector<Map> g_funcs;  // by host address
uintptr_t g_code_lo = 0, g_code_hi = 0;

void LoadFuncs() {
    HMODULE m = GetModuleHandleW(L"FightNight2.dll");
    if (!m) return;
    auto* p = reinterpret_cast<const X86FuncMapping*>(GetProcAddress(m, "X86FuncMappings"));
    if (!p) return;
    for (; p->host; p++) g_funcs.push_back({reinterpret_cast<uintptr_t>(p->host), p->guest});
    std::sort(g_funcs.begin(), g_funcs.end(), [](const Map& a, const Map& b) { return a.host < b.host; });
    g_code_lo = reinterpret_cast<uintptr_t>(m);
    IMAGE_NT_HEADERS* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(g_code_lo + reinterpret_cast<IMAGE_DOS_HEADER*>(m)->e_lfanew);
    g_code_hi = g_code_lo + nt->OptionalHeader.SizeOfImage;
}
// the guest function a host address is in; 0 outside the game's code (the runtime: kernel, audio, a host memcpy)
uint32_t GuestOf(uintptr_t rip) {
    if (rip < g_code_lo || rip >= g_code_hi || g_funcs.empty()) return 0;
    auto it = std::upper_bound(g_funcs.begin(), g_funcs.end(), rip, [](uintptr_t r, const Map& m) { return r < m.host; });
    if (it == g_funcs.begin()) return 0;
    return std::prev(it)->guest;
}

constexpr int kSeen = 200;
std::atomic<bool> g_on{false};
uint8_t* g_base = nullptr;
std::mutex g_lock;
struct Key {
    DWORD thread;
    uint32_t func;
    uint32_t page;
    bool operator<(const Key& o) const {
        return thread != o.thread ? thread < o.thread : func != o.func ? func < o.func : page < o.page;
    }
};
std::map<Key, uint32_t> g_hits;
std::map<uint32_t, int> g_seen;  // faults by page
std::map<uintptr_t, uint32_t> g_host_rips;  // runtime (non-guest) writers, by host address
thread_local uint8_t* t_reprotect = nullptr;
DWORD g_game_thread = 0;

LONG CALLBACK Handler(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_SINGLE_STEP && t_reprotect) {
        DWORD old;
        if (g_on.load()) VirtualProtect(t_reprotect, 4096, PAGE_READONLY, &old);
        t_reprotect = nullptr;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (code != EXCEPTION_ACCESS_VIOLATION || e->ExceptionRecord->NumberParameters < 2 ||
        e->ExceptionRecord->ExceptionInformation[0] != 1)
        return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t at = e->ExceptionRecord->ExceptionInformation[1];
    if (!g_base || at < reinterpret_cast<uintptr_t>(g_base) || at >= reinterpret_cast<uintptr_t>(g_base) + 0x100000000ull)
        return EXCEPTION_CONTINUE_SEARCH;
    const uint32_t va = uint32_t(at - reinterpret_cast<uintptr_t>(g_base)) & ~0xFFFu;
    uint8_t* page = g_base + va;
    DWORD old;
    if (!VirtualProtect(page, 4096, PAGE_READWRITE, &old)) return EXCEPTION_CONTINUE_SEARCH;
    bool again = false;
    {
        std::lock_guard l(g_lock);
        const uintptr_t rip = e->ContextRecord->Rip;
        const uint32_t f = GuestOf(rip);
        g_hits[{GetCurrentThreadId(), f, va}]++;
        if (!f) g_host_rips[rip]++;
        again = g_on.load() && ++g_seen[va] < kSeen;
    }
    if (again) {
        t_reprotect = page;
        e->ContextRecord->EFlags |= 0x100;
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}

// the host is about to read a file into guest memory: its pages opened first (a protected page fails the read) and put
// down as written by this thread from outside the game's code (0xFFFFFFFF), which a rewind leaves alone
void HostWrites(void* host, size_t size) {
    if (!g_on.load() || !g_base) return;
    const uintptr_t a = reinterpret_cast<uintptr_t>(host), b = reinterpret_cast<uintptr_t>(g_base);
    if (a < b || a >= b + 0x100000000ull || !size) return;
    const uint32_t lo = uint32_t(a - b) & ~0xFFFu, hi = uint32_t(a - b + size - 1) & ~0xFFFu;
    std::lock_guard l(g_lock);
    for (uint32_t va = lo;; va += 0x1000) {
        DWORD old;
        VirtualProtect(g_base + va, 4096, PAGE_READWRITE, &old);
        g_hits[{GetCurrentThreadId(), 0xFFFFFFFFu, va}]++;
        g_seen[va] = kSeen;
        if (va == hi) break;
    }
}

std::vector<std::pair<uint32_t, uint32_t>> Runs() {  // [va, size) of every page to watch
    std::vector<std::pair<uint32_t, uint32_t>> r;
    auto add = [&](uint32_t va) {
        if (!r.empty() && r.back().first + r.back().second == va) r.back().second += mem::kPage;
        else r.push_back({va, mem::kPage});
    };
    for (uint32_t va = mem::kUserLow; va < mem::kUserHigh; va += mem::kPage)
        if (mem::IsCommitted(va)) add(va);
    for (uint32_t va = mem::kContiguousBase + mem::kKernelDataSize; va < mem::kContiguousBase + mem::kPhysicalSize;
         va += mem::kPage)
        add(va);
    return r;
}

void Protect(bool on) {
    for (auto [va, size] : Runs()) {
        DWORD old;
        VirtualProtect(g_base + va, size, on ? PAGE_READONLY : PAGE_READWRITE, &old);
    }
}

void Report() {
    std::lock_guard l(g_lock);
    // writers: (thread, function) -> pages, writes
    struct W {
        uint32_t pages = 0, writes = 0;
        std::string where;
    };
    std::map<std::pair<DWORD, uint32_t>, W> writers;
    std::map<uint32_t, std::map<DWORD, uint32_t>> by_page;  // page -> thread -> writes
    for (auto& [k, n] : g_hits) {
        W& w = writers[{k.thread, k.func}];
        w.pages++, w.writes += n;
        if (w.pages <= 6) {
            char b[16];
            std::snprintf(b, sizeof b, " %08X", k.page);
            w.where += b;
        }
        by_page[k.page][k.thread] += n;
    }
    LOGR("rbwho: game thread %lu; %zu writers, %zu pages", g_game_thread, writers.size(), by_page.size());
    std::vector<std::pair<std::pair<DWORD, uint32_t>, W>> list(writers.begin(), writers.end());
    std::sort(list.begin(), list.end(), [](auto& a, auto& b) {
        return a.first.first != b.first.first ? a.first.first < b.first.first : a.second.writes > b.second.writes;
    });
    for (auto& [k, w] : list)
        LOGR("rbwho: thread %lu%s func %08X: %u pages, %u writes:%s", k.first, k.first == g_game_thread ? " (game)" : "",
             k.second, w.pages, w.writes, w.where.c_str());
    int game_only = 0, shared = 0, other_only = 0;
    std::string sh;
    for (auto& [page, th] : by_page) {
        const bool game = th.count(g_game_thread) != 0;
        if (game && th.size() == 1) game_only++;
        else if (game) {
            shared++;
            char b[64];
            std::snprintf(b, sizeof b, " %08X(%zu)", page, th.size());
            if (sh.size() < 1500) sh += b;
        } else other_only++;
    }
    LOGR("rbwho: pages: %d game thread only, %d shared with other threads, %d other threads only", game_only, shared,
         other_only);
    LOGR("rbwho: shared:%s", sh.c_str());
    std::vector<std::pair<uintptr_t, uint32_t>> host(g_host_rips.begin(), g_host_rips.end());
    std::sort(host.begin(), host.end(), [](auto& a, auto& b) { return a.second > b.second; });
    HMODULE exe = GetModuleHandleW(nullptr);
    for (size_t i = 0; i < host.size() && i < 20; i++)
        LOGR("rbwho: runtime writer exe+%llX: %u", (unsigned long long)(host[i].first - reinterpret_cast<uintptr_t>(exe)),
             host[i].second);
}

}  // namespace

// for the rewind test (rollback.cpp, FN2_RB_TEST2): watch the writes from now on the calling (game) thread's frames
void WhoBegin() {
    if (!g_base) {
        g_base = mem::Base();
        LoadFuncs();
        AddVectoredExceptionHandler(1, Handler);
        mem::g_host_writes = HostWrites;
    }
    {
        std::lock_guard l(g_lock);
        g_seen.clear();
    }
    g_game_thread = GetCurrentThreadId();
    g_on = true;
    Protect(true);
}
// stop watching; the pages a rewind must leave alone are added to keep: every page another thread wrote, and every page
// the game thread wrote from the sound engine's code [lo, hi) (its queues and voices live with the sound thread)
void WhoEnd(std::vector<uint32_t>& keep, uint32_t lo, uint32_t hi, std::vector<uint32_t>* host_pages) {
    g_on = false;
    Protect(false);
    std::lock_guard l(g_lock);
    if (host_pages) {  // threads that never ran the game's code in the watch: the host's own (GPU, audio, input)
        std::map<DWORD, bool> guest;
        for (auto& [k, n] : g_hits) guest[k.thread] = guest[k.thread] || (k.func != 0 && k.func != 0xFFFFFFFFu);
        for (auto& [k, n] : g_hits)
            if (k.thread != g_game_thread && !guest[k.thread]) host_pages->push_back(k.page);
        std::sort(host_pages->begin(), host_pages->end());
        host_pages->erase(std::unique(host_pages->begin(), host_pages->end()), host_pages->end());
    }
    for (auto& [k, n] : g_hits)
        if (k.thread != g_game_thread || (k.func >= lo && k.func < hi) || k.func == 0xFFFFFFFFu) keep.push_back(k.page);
    std::sort(keep.begin(), keep.end());
    keep.erase(std::unique(keep.begin(), keep.end()), keep.end());
    g_hits.clear();
    g_host_rips.clear();
}

// rollback.cpp's FightFrame, on the game thread, once a fight frame
void WhoFrame(uint32_t frame) {
    if (!WhoOn()) return;
    if (frame == 200) {
        g_base = mem::Base();
        LoadFuncs();
        LOGR("rbwho: %zu functions, code %p..%p", g_funcs.size(), (void*)g_code_lo, (void*)g_code_hi);
        AddVectoredExceptionHandler(1, Handler);
        g_game_thread = GetCurrentThreadId();
        g_on = true;
        Protect(true);
    } else if (frame == 202 && g_on) {
        g_on = false;
        Protect(false);
        Report();
    }
}
bool WhoActive() { return WhoOn(); }

}  // namespace fn2::rb
#else
#include <vector>
namespace fn2::rb {
void WhoFrame(unsigned) {}
void WhoBegin() {}
void WhoEnd(std::vector<unsigned>&, unsigned, unsigned, std::vector<unsigned>*) {}
bool WhoActive() { return false; }
}  // namespace fn2::rb
#endif
