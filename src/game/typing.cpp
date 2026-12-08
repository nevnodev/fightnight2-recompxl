// Typing with the PC keyboard on the game's on-screen keyboard (cafeLib/stdVirKB, _root.gVKB: the profile name,
// Create Champ's names and nickname). EA's keyboard has a path for a real keyboard: its localEventHandler(code,
// controllerID, ascii) hands controller 254 to realKblocalEventHandler (13 done, 8 back, 27 escape, 32 space, else the
// character's key). Each typed key is sent through main's gEH.submitKeyEvent(code, "254"). Off by default
// (FN2_PC_TYPING=1): in tests no event has reached the keyboard yet (2026-12-08), see g_enabled.
//
// menus.cpp edits the keyboard's movie as it loads so that it says when it opens and closes: display()'s
// callGF("FE_IsOnline") is renamed FN2_VKBOPEN (the function table's lookup is then pointed back at FE_IsOnline), and
// close()'s only Trace now calls callGF2, rewritten to callGF("FN2_VKBCLOSE"). While it is open the window's characters
// (WM_CHAR) are queued and sent from controller 1's poll on the thread that runs the menus (the one that opened the
// keyboard; the runtime's port poller and other threads poll too, and must not run guest code), through the game's
// own call of an ActionScript function by name (0x19EDF0, cdecl: the name, 0, 0, the argument count, then each
// argument as a string, as 0xBB300 calls gSM.changeMemcardScreen). The keys' bindings are held off meanwhile: while the
// keyboard plays, controller 1 is left at rest, so a W does not move the highlight and Backspace does not leave the
// screen. A pad pressed takes over (input::UsingKeyboard), and on close what is held stays from the game until let go.
// Each character sent is said through the screen reader add-on (fn2access_Speak in the version.dll beside the exe, if
// it exports it), as an edit box echoes typing; the add-on itself says what Backspace deletes, from the field's text.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace fn2 {
namespace {
constexpr uint32_t kCallAs = 0x19EDF0;  // (name, 0, 0, count, string arguments ...), cdecl
constexpr uint32_t kWmChar = 0x102;

// Not working yet: the game's own calls by name reach gEH (gSM answers, gEH.getCurrentLocalEventHandler is a
// function) but no key event reaches the keyboard (no sound, no text). Off unless FN2_PC_TYPING=1, so the keyboard's
// arrow and Enter bindings work as before on the on-screen keyboard.
const bool g_enabled = [] {
    const char* e = std::getenv("FN2_PC_TYPING");
    return e && *e == '1';
}();
std::atomic<bool> g_open{false};
std::mutex g_lock;
std::deque<uint8_t> g_chars;  // characters typed, not yet sent
std::atomic<kernel::Thread*> g_menus{nullptr};  // the guest thread that opened the keyboard (runs the menus)

void Say(const std::string& text) {
#ifdef _WIN32
    using SpeakFn = void (*)(const char*);
    static SpeakFn fn = [] {
        wchar_t path[MAX_PATH];
        DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (!n || n >= MAX_PATH) return SpeakFn(nullptr);
        std::wstring dll(path, n);
        dll = dll.substr(0, dll.find_last_of(L"\\/") + 1) + L"version.dll";
        HMODULE m = GetModuleHandleW(dll.c_str());
        return m ? reinterpret_cast<SpeakFn>(GetProcAddress(m, "fn2access_Speak")) : SpeakFn(nullptr);
    }();
    if (fn && !text.empty()) fn(text.c_str());
#else
    (void)text;
#endif
}

// a character as a screen reader names it when typed
std::string Spoken(uint8_t c) {
    if (c == ' ') return "space";
    return std::string(1, char(c));
}

uint32_t g_buf = 0;  // guest copies of the name and the arguments
uint32_t Put(uint32_t at, const char* s) {
    const uint32_t n = uint32_t(std::strlen(s));
    std::memcpy(kernel::HostPtr(g_buf + at), s, n + 1);
    return g_buf + at;
}
}  // namespace

// menus.cpp: the keyboard said it opened or closed (its renamed callGF names)
void TypingEvent(const std::string& name) {
    if (name == "FN2_VKBOPEN") {
        {
            std::lock_guard<std::mutex> hold(g_lock);
            g_chars.clear();
        }
        g_menus = kernel::Current();
        g_open = true;
        LOGR("fn2: the on-screen keyboard opened: the PC keyboard types into it");
    } else if (name == "FN2_VKBCLOSE") {
        if (!g_open.exchange(false)) return;
        {
            std::lock_guard<std::mutex> hold(g_lock);
            g_chars.clear();
        }
        input::SwallowHeld();  // Enter or Escape, still down, is not A or START on the screen behind
        LOGR("fn2: the on-screen keyboard closed");
    }
}

// window thread: characters while the keyboard is open (true: taken, the host leaves it)
bool TypingMessage(void* /*hwnd*/, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* /*result*/) {
    if (!g_enabled || msg != kWmChar || !g_open || app::OverlayOpen()) return false;
    const bool repeat = (lp & (1 << 30)) != 0;
    uint8_t c = 0;
    if (wp == 13 || wp == 27) {
        if (repeat) return true;  // held from before the keyboard opened, or held on: once only
        c = uint8_t(wp);
    } else if (wp == 8 || wp == 32 || (wp >= '0' && wp <= '9') || (wp >= 'A' && wp <= 'Z') ||
               (wp >= 'a' && wp <= 'z')) {
        c = uint8_t(wp);
    } else {
        return false;  // nothing the keyboard has
    }
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_chars.size() < 64) g_chars.push_back(c);
    return true;
}

// controller 1's poll, on the game's thread (test_pad.cpp)
void TypingPad(input::Pad& pad) {
    if (!g_enabled || !g_open) return;
    if (input::UsingKeyboard()) {  // the keys' bindings held off: the characters do the typing
        pad.buttons = 0;
        std::memset(pad.analog, 0, sizeof(pad.analog));
        pad.lx = pad.ly = pad.rx = pad.ry = 0;
    }
    std::deque<uint8_t> chars;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        chars.swap(g_chars);
    }
    if (chars.empty()) return;
    kernel::Thread* self = kernel::Current();
    if (!self || self != g_menus.load() || !self->ctx) {  // not the menus' thread: they wait for its poll
        std::lock_guard<std::mutex> hold(g_lock);
        for (auto it = chars.rbegin(); it != chars.rend(); ++it) g_chars.push_front(*it);
        while (g_chars.size() > 64) g_chars.pop_back();
        return;
    }
    if (!g_buf) g_buf = mem::AllocSystem(128);
    X86Context& ctx = *self->ctx;
    for (uint8_t c : chars) {
        if (!g_open) break;  // Enter or Escape closed it
        char code[8];
        std::snprintf(code, sizeof(code), "%u", unsigned(c));
        kernel::CallGuest(ctx, kCallAs, {Put(0, "gEH.submitKeyEvent"), 0, 0, 2, Put(48, code), Put(64, "254")});
        if (c >= 32) Say(Spoken(c));  // Backspace: the add-on reads the field and says what went
    }
}
}  // namespace fn2
