// The built-in screen reader's start, speech, log and keys: what FN2Access's main.c and speech.c did as a version.dll,
// here as part of the game (access.h). The menu reading itself is access_menu.cpp and access_hooks.cpp.
#include "game/access.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <cstring>
#include <thread>

#ifndef _WIN32
#include <windows.h>  // the host's Win32 names: GetAsyncKeyState
#endif

#include "app/app.h"
#include "core/log.h"
#include "core/speech.h"
#include "kernel/memory.h"

volatile ULONGLONG g_ext_speak_at = 0;

namespace {
std::atomic<bool> g_on{false};
std::FILE* g_log = nullptr;
std::mutex g_log_lock;
std::string g_last;  // for the repeat key
std::mutex g_last_lock;
const auto g_t0 = std::chrono::steady_clock::now();
}  // namespace

#ifndef _WIN32
uint64_t AccessTicks() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_t0).count()) +
           1;
}

int WideCharToMultiByte(unsigned, unsigned, const WCHAR* w, int, char* out, int cap, const char*, int*) {
    int n = 0;
    auto put = [&](char c) {
        if (n < cap - 1) out[n++] = c;
    };
    for (; *w; w++) {
        uint32_t c = *w;
        if (c >= 0xD800 && c < 0xDC00 && w[1] >= 0xDC00 && w[1] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (*++w - 0xDC00);
        if (c < 0x80) put(char(c));
        else if (c < 0x800) put(char(0xC0 | c >> 6)), put(char(0x80 | (c & 0x3F)));
        else if (c < 0x10000) put(char(0xE0 | c >> 12)), put(char(0x80 | ((c >> 6) & 0x3F))), put(char(0x80 | (c & 0x3F)));
        else put(char(0xF0 | c >> 18)), put(char(0x80 | ((c >> 12) & 0x3F))), put(char(0x80 | ((c >> 6) & 0x3F))),
             put(char(0x80 | (c & 0x3F)));
    }
    if (cap > 0) out[n] = 0;
    return n + 1;
}
#endif

#ifndef _WIN32
bool IsBadReadPtr(const void* p_v, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(p_v);
    const uint8_t* base = mem::Base();
    if (p < base || !n) return true;
    uint64_t lo = uint64_t(p - base), hi = lo + n;
    if (hi > 0x100000000ull) return true;
    for (uint64_t a = lo & ~0xFFFull; a < hi; a += 0x1000)
        if (!mem::IsCommitted(uint32_t(a))) return true;
    return false;
}
#endif

void CopyBytes(void* dst, const void* src, size_t n) { std::memcpy(dst, src, n); }

// logs/fn2-access.log beside the game, as the add-on wrote it
void LogRaw(const char* s) {
    std::lock_guard lock(g_log_lock);
    if (!g_log) return;
    uint64_t ms = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_t0).count());
    std::fprintf(g_log, "[%6u.%03u] %s\n", unsigned(ms / 1000), unsigned(ms % 1000), s);
    std::fflush(g_log);
}

void LogF(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    LogRaw(buf);
}

void Speak(const char* utf8) {
    if (!utf8 || !utf8[0]) return;
    // the title's "PRESS START": on PC the A button (Enter) takes it, so that is what is said
    std::string fixed;
    if (const char* p = std::strstr(utf8, "PRESS START"); p && !p[11]) {
        fixed.assign(utf8, p - utf8);
        fixed += "PRESS A";
        utf8 = fixed.c_str();
    }
    {
        std::lock_guard lock(g_last_lock);
        g_last = utf8;
    }
    LogF("SAY \"%s\"", utf8);
    speech::Say(utf8);
}

void SpeakRepeat(void) {
    std::string again;
    {
        std::lock_guard lock(g_last_lock);
        again = g_last;
    }
    if (!again.empty()) speech::Say(again);
}

namespace fn2::access {

bool On() { return g_on.load(std::memory_order_relaxed); }

// the screen_reader setting, decided once: auto is on while a screen reader runs; on Windows it waits for this
// port's NVDA speech, the add-on's version.dll doing the reading there meanwhile
void Init() {
    const std::string& want = app::Get().screen_reader;
    // the fn2-access add-on's version.dll reads the same menus: with it loaded the built-in reader stays out (two
    // readers, one log file). Otherwise auto is on while a screen reader runs: NVDA on Windows, VoiceOver on a Mac
    const bool addon = speech::AddOn();
    const bool on = !addon && (want == "on" || (want == "auto" && speech::Active()));
    if (addon && want != "off") LOGR("fn2: screen reader left to the fn2-access add-on (version.dll)");
    LOGR("fn2: screen reader %s (screen_reader = %s)", on ? "on" : "off", want.c_str());
    if (!on) return;
    std::error_code ec;
    std::filesystem::create_directories(app::ExeDir() / "logs", ec);
    g_log = std::fopen((app::ExeDir() / "logs" / "fn2-access.log").string().c_str(), "w");
    LogRaw("fn2-access built in (menu speech)");
    MenuInit();
    // the call logging only with fn2-access-debug.txt beside the game; it slows the menus down a lot
    HooksInit(std::filesystem::exists(app::ExeDir() / "fn2-access-debug.txt", ec));
    SoundToneInit();
    g_on = true;
    // the add-on's watcher loop: the menu reader's timers, the bag's rest tone, Ctrl+Shift+M (a log marker) and
    // Ctrl+Shift+R (the last announcement again)
    std::thread([] {
        unsigned mark = 0;
        bool m_down = false, r_down = false;
        for (;;) {
            bool cs = (GetAsyncKeyState(0x11) & 0x8000) && (GetAsyncKeyState(0x10) & 0x8000);  // ctrl, shift
            bool m_now = cs && (GetAsyncKeyState('M') & 0x8000);
            bool r_now = cs && (GetAsyncKeyState('R') & 0x8000);
            if (m_now && !m_down) LogF("---------------- MARK %u ----------------", ++mark);
            if (r_now && !r_down) SpeakRepeat();
            m_down = m_now;
            r_down = r_now;
            MenuTick();
            PostTick();
            SoundTick();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
    }).detach();
}

}  // namespace fn2::access
