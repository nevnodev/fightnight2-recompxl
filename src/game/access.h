// The screen reader built in: FN2Access (github.com/nevnodev/FN2Access, 0.2.0) as part of the game. Its menu reading
// (access_menu.cpp), game menu and value hooks (access_hooks.cpp) and training tones (access_sound.cpp) are its C
// sources nearly as they are, so a fix there carries over line for line; what differs is how they are wired in:
// - its inline detours of FightNight2.dll's exports are X86_FUNC overrides of the same guest functions here
//   (ACCESS_HOOK), each calling the original body through a GuestFn
// - speech goes through core/speech (VoiceOver on a Mac; on Windows the add-on's version.dll, for now)
// - the few Win32 calls it makes are below, off Windows
// It runs when the screen_reader setting says so (access.cpp: on, off, or auto: VoiceOver on, or on Windows never
// while the add-on DLL may do the same reading).
#pragma once
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#ifndef _WIN32
#include <strings.h>
#endif

#include "cpu/x86_ops.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
// ---- the Win32 names the add-on's sources use ----
typedef unsigned long long ULONGLONG;
typedef long LONG;
inline LONG InterlockedExchange(volatile LONG* p, LONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
typedef char16_t WCHAR;
uint64_t AccessTicks();  // milliseconds, steady (access.cpp)
inline ULONGLONG GetTickCount64() { return AccessTicks(); }
inline int lstrlenA(const char* s) { return int(std::strlen(s)); }
inline int lstrcmpA(const char* a, const char* b) { return std::strcmp(a, b); }
inline int lstrcmpiA(const char* a, const char* b) { return strcasecmp(a, b); }
inline char* lstrcpynA(char* d, const char* s, int n) {
    if (n <= 0) return d;
    int i = 0;
    for (; i < n - 1 && s[i]; i++) d[i] = s[i];
    d[i] = 0;
    return d;
}
inline char* lstrcpyA(char* d, const char* s) { return std::strcpy(d, s); }
// host memory the guest owns: committed guest pages (the add-on asked Windows)
bool IsBadReadPtr(const void* p, size_t n);
inline char* lstrcatA(char* d, const char* s) { return std::strcat(d, s); }
// wsprintfA has no size: the add-on's buffers are big enough for what it writes, 1024 at most
inline int wvsprintfA(char* out, const char* fmt, va_list ap) { return std::vsnprintf(out, 1024, fmt, ap); }
inline int wsprintfA(char* out, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(out, 1024, fmt, ap);
    va_end(ap);
    return n;
}
struct CRITICAL_SECTION {
    std::recursive_mutex* m = nullptr;
};
inline void InitializeCriticalSection(CRITICAL_SECTION* c) {
    if (!c->m) c->m = new std::recursive_mutex;
}
inline void EnterCriticalSection(CRITICAL_SECTION* c) {
    InitializeCriticalSection(c);
    c->m->lock();
}
inline void LeaveCriticalSection(CRITICAL_SECTION* c) { c->m->unlock(); }
struct SRWLOCK {
    std::mutex m;
};
#define SRWLOCK_INIT {}
inline void AcquireSRWLockExclusive(SRWLOCK* l) { l->m.lock(); }
inline void ReleaseSRWLockExclusive(SRWLOCK* l) { l->m.unlock(); }
#define CP_UTF8 65001
// UTF-16 to UTF-8, as WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, 0, 0) is used
int WideCharToMultiByte(unsigned, unsigned, const WCHAR* w, int, char* out, int cap, const char*, int*);
#endif

typedef uint8_t u8;
// the recompiled code's CPU state: the add-on's X86Regs is its leading registers
typedef X86Context X86Regs;
// a guest function's original body
typedef void (*GuestFn)(X86Regs* ctx, uint8_t* base);

void CopyBytes(void* dst, const void* src, size_t n);
void LogRaw(const char* s);
void LogF(const char* fmt, ...);
void SoundTick(void);
void TrainingScore(char* out, int cap);
void SoundToneInit(void);  // access_sound.cpp: the tones, made once

// speech (access.cpp): through core/speech, the last text kept for the repeat key
void Speak(const char* utf8);
void SpeakRepeat(void);

// access_menu.cpp
void MenuInit(void);
void MenuOnCommand(const char* cmd);
void MenuOnText(const char* id, const char* text);
void MenuTick(void);
void MenuQuiet(int ms);  // the texts drawn for that long not read (a screen of ours redrawing its rows)
void MenuOwnShown(const char* focus);  // menus.cpp shows a real menu of its own and says it (focus: its first row):
                                       // its first draw is not read
void MenuOnGameTitle(const char* text);
void MenuOnGameItem(const char* text);
// access_create.cpp -> access_menu.cpp: a Create Champ slider moved to value (0..100). which: the head screen's
// sliders 0 left stick left/right, 1 left stick up/down, 2 right stick left/right, 3 right stick up/down; 4 muscle,
// 5 fat (the build screen)
void MenuSlider(int which, int value);
// access_menu.cpp: a text whose first lost bytes were overwritten, rebuilt from a label on the screen that ends with
// the text's start; 1 if one did
int MenuRepairByLabel(const char* rest, int lost, char* out, int cap);
namespace fn2 {
// access_create.cpp: Create Champ's ratings as the ratings screen loaded them (row 0 POWER .. 7 CUTS), and a step
bool CreateRating(int row, int* value, int* lo, int* hi);
void CreateRatingSet(int row, int value);
}  // namespace fn2
void PostTick(void);  // access_hooks.cpp

// the time of the runtime's last speech for the settings window (the add-on's fn2access_Speak), which menu reading
// keeps quiet after
extern volatile ULONGLONG g_ext_speak_at;

namespace fn2::access {
void Init();  // access.cpp, from fn2::Init: the setting, then the hooks, log and timers
// the screen reader runs (the setting, decided once at the start)
bool On();
// access_hooks.cpp: hook i of its table, around the original body orig (for a function src/game overrides already)
void Around(uint32_t va, X86Context& ctx, uint8_t* base, void (*orig)(X86Context&, uint8_t*));
void HooksInit(int verbose);
}  // namespace fn2::access

// one guest function's override: when the screen reader is off, the original as if nothing were here
#define ACCESS_HOOK(addr, fn)                                                    \
    X86_EXTERN_FUNC(__imp__sub_##addr);                                          \
    X86_FUNC(sub_##addr) {                                                       \
        if (!fn2::access::On()) return __imp__sub_##addr(ctx, base);             \
        fn(&ctx, base);                                                          \
    }                                                                            \
    static void Orig_##addr(X86Regs* c, uint8_t* b) { __imp__sub_##addr(*c, b); }
