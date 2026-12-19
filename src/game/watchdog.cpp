// Frame stall watchdog: when the game thread has not finished a frame for half a second, the log gets what it is doing.
// Some players see a rare freeze (a frame of about 1.04 s at boot or in the menus, once 3.7 s on the EA Trax screen)
// that a sampling run could not catch, so the game catches it itself: a thread checks every 50 ms how many frames the
// game has handed to the screen (the two callers of D3DDevice_Swap, 0x218960 and 0x219000), and when the count has not
// moved for 500 ms it suspends the game thread, walks its stack and logs it, again every second while it lasts, then
// how long the stall was. Nothing is logged while the game is paused because its window is not in front.
#ifdef _WIN32  // Win32 stack walking; elsewhere the frames go uncounted
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>

#include "app/app.h"
#include "core/log.h"
#include "kernel/kernel.h"

namespace fn2 {
namespace {
std::atomic<uint32_t> g_frames{0};
HANDLE g_game = nullptr;
std::once_flag g_started;

constexpr int kDepth = 24;

// the game thread's return addresses, taken while it is suspended (no allocation, no locks the thread could hold)
int Capture(HANDLE thread, DWORD64* out) {
    if (SuspendThread(thread) == DWORD(-1)) return 0;
    int n = 0;
    CONTEXT c{};
    c.ContextFlags = CONTEXT_FULL;
    if (GetThreadContext(thread, &c)) {
        while (n < kDepth && c.Rip) {
            out[n++] = c.Rip;
            DWORD64 image = 0;
            RUNTIME_FUNCTION* fn = RtlLookupFunctionEntry(c.Rip, &image, nullptr);
            if (!fn) {  // a leaf function: the return address is at the top of the stack
                c.Rip = *reinterpret_cast<DWORD64*>(c.Rsp);
                c.Rsp += 8;
                continue;
            }
            void* handler = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c.Rip, fn, &c, &handler, &frame, nullptr);
        }
    }
    ResumeThread(thread);
    return n;
}

// the game's own code is FightNight2.dll, which has no symbols but exports every guest function (__imp__sub_XXXXXXXX)
struct Export {
    DWORD rva;
    const char* name;
};
std::vector<Export> g_exports;
HMODULE g_code = nullptr;

void ReadExports() {
    g_code = GetModuleHandleA("FightNight2.dll");
    if (!g_code) return;
    auto* base = reinterpret_cast<const uint8_t*>(g_code);
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress) return;
    auto* ex = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
    auto* names = reinterpret_cast<const DWORD*>(base + ex->AddressOfNames);
    auto* ords = reinterpret_cast<const WORD*>(base + ex->AddressOfNameOrdinals);
    auto* fns = reinterpret_cast<const DWORD*>(base + ex->AddressOfFunctions);
    for (DWORD i = 0; i < ex->NumberOfNames; i++) {
        const char* n = reinterpret_cast<const char*>(base + names[i]);
        if (std::strncmp(n, "__imp__", 7) == 0) n += 7;
        g_exports.push_back({fns[ords[i]], n});
    }
    std::sort(g_exports.begin(), g_exports.end(), [](const Export& x, const Export& y) { return x.rva < y.rva; });
}

std::string Name(DWORD64 a) {
    char out[320];
    const auto code = reinterpret_cast<DWORD64>(g_code);
    if (g_code && a >= code && a - code < 0x80000000ull && !g_exports.empty()) {
        const DWORD rva = DWORD(a - code);
        auto it = std::upper_bound(g_exports.begin(), g_exports.end(), rva,
                                   [](DWORD r, const Export& e) { return r < e.rva; });
        if (it != g_exports.begin()) {
            --it;
            std::snprintf(out, sizeof out, "%s+%X", it->name, unsigned(rva - it->rva));
            return out;
        }
    }
    alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256] = {};
    auto* s = reinterpret_cast<SYMBOL_INFO*>(buf);
    s->SizeOfStruct = sizeof(SYMBOL_INFO);
    s->MaxNameLen = 255;
    DWORD64 off = 0;
    if (SymFromAddr(GetCurrentProcess(), a, &off, s)) {
        std::snprintf(out, sizeof out, "%s+%llX [+%llX]", s->Name, static_cast<unsigned long long>(off),
                      static_cast<unsigned long long>(a - s->ModBase));
        return out;
    }
    HMODULE m = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(a), &m)) {
        GetModuleFileNameA(m, path, MAX_PATH);
    }
    const char* file = std::strrchr(path, '\\');
    std::snprintf(out, sizeof out, "%s+%llX", file ? file + 1 : path,
                  static_cast<unsigned long long>(a - reinterpret_cast<DWORD64>(m)));
    return out;
}

void Watch() {
    using clock = std::chrono::steady_clock;
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(GetCurrentProcess(), nullptr, TRUE);
    ReadExports();
    uint32_t seen = g_frames.load();
    auto moved = clock::now();
    auto next_report = clock::time_point::max();
    bool stalled = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const uint32_t now_frames = g_frames.load();
        const auto now = clock::now();
        if (now_frames != seen || app::Paused()) {
            if (stalled) {
                LOGR("fn2: frame stall over: the game thread was stuck %.2f s",
                     std::chrono::duration<double>(now - moved).count());
            }
            seen = now_frames;
            moved = now;
            stalled = false;
            continue;
        }
        if (now - moved < std::chrono::milliseconds(500)) continue;
        if (stalled && now < next_report) continue;
        DWORD64 frames[kDepth];
        const int n = Capture(g_game, frames);
        std::string stack;
        for (int i = 0; i < n; i++) {
            if (i) stack += " < ";
            stack += Name(frames[i]);
        }
        LOGR("fn2: frame stall, the game thread stuck %.2f s so far: %s",
             std::chrono::duration<double>(now - moved).count(), stack.c_str());
        stalled = true;
        next_report = now + std::chrono::seconds(1);
    }
}

// a boot that never reaches its first frame: 6 s after the start with nothing shown, every thread's stack once
void BootWatch() {
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(6));
        if (g_frames.load()) return;
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(GetCurrentProcess(), nullptr, TRUE);
        ReadExports();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 te{};
        te.dwSize = sizeof te;
        const DWORD me = GetCurrentThreadId(), pid = GetCurrentProcessId();
        for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
            if (te.th32OwnerProcessID != pid || te.th32ThreadID == me) continue;
            HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
            if (!t) continue;
            DWORD64 frames[kDepth];
            const int n = Capture(t, frames);
            CloseHandle(t);
            std::string stack;
            for (int i = 0; i < n; i++) stack += (i ? " < " : "") + Name(frames[i]);
            LOGR("fn2: no frame 6 s after the start: thread %lx: %s", te.th32ThreadID, stack.c_str());
        }
        CloseHandle(snap);
    }).detach();
}

void Frame() {
    std::call_once(g_started, [] {
        if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_game,
                             THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)) {
            LOGR("fn2: the frame stall watchdog has no handle to the game thread");
            return;
        }
        std::thread(Watch).detach();
        LOGR("fn2: frame stall watchdog on (stalls over 0.5 s are logged with the game thread's stack)");
    });
    g_frames.fetch_add(1, std::memory_order_relaxed);
}
}  // namespace
void StartBootWatch() { BootWatch(); }
// the calling thread's own stack, named (research: where in the game a hook runs)
std::string HereStack() {
    if (g_exports.empty()) ReadExports();
    void* frames[40];
    const USHORT n = RtlCaptureStackBackTrace(1, 40, frames, nullptr);
    std::string s;
    for (USHORT i = 0; i < n; i++) {
        const std::string nm = Name(reinterpret_cast<DWORD64>(frames[i]));
        if (nm.rfind("sub_", 0) != 0) continue;  // the game's functions only
        s += (s.empty() ? "" : " < ") + nm;
    }
    return s;
}
// the game thread's stack as it is now, from another thread (research: what a frame waits on)
std::string GameStack() {
    if (!g_game) return "no game thread";
    if (g_exports.empty()) ReadExports();
    DWORD64 at[kDepth];
    const int n = Capture(g_game, at);
    std::string s;
    for (int i = 0; i < n; i++) s += (s.empty() ? "" : " < ") + Name(at[i]);
    return s;
}
// every other thread's stack that is in the game's code, logged (research: what a thread not at a wait is doing)
void AllStacks(const char* why) {
    if (g_exports.empty()) ReadExports();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te{};
    te.dwSize = sizeof te;
    const DWORD me = GetCurrentThreadId(), pid = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == me) continue;
        HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!t) continue;
        DWORD64 frames[kDepth];
        const int n = Capture(t, frames);
        CloseHandle(t);
        std::string stack;
        bool game = false;
        for (int i = 0; i < n; i++) {
            const std::string nm = Name(frames[i]);
            game |= nm.rfind("sub_", 0) == 0;
            stack += (i ? " < " : "") + nm;
        }
        if (game) LOGR("rbstack: %s: thread %lx: %s", why, te.th32ThreadID, stack.c_str());
    }
    CloseHandle(snap);
}
void RbStacks(const char* where) {
    static const bool on = std::getenv("FN2_RB_STACKS") != nullptr;
    static std::atomic<int> said{0};
    if (!on || kernel::R32(0x37DE1C) == 0) return;  // in a fight
    if (said.fetch_add(1) < 12) LOGR("rbstack: %s: %s", where, HereStack().c_str());
}
}  // namespace fn2

X86_EXTERN_FUNC(__imp__sub_00218960);
X86_FUNC(sub_00218960) {
    fn2::Frame();
    fn2::RbStacks("present 0x218960");
    __imp__sub_00218960(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_00219000);
X86_FUNC(sub_00219000) {
    fn2::Frame();
    fn2::RbStacks("present 0x219000");
    __imp__sub_00219000(ctx, base);
}

#else
#include <string>
namespace fn2 {
std::string GameStack() { return std::string(); }
void AllStacks(const char*) {}
void RbStacks(const char*) {}
}  // namespace fn2
#endif  // _WIN32
