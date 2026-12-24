// Typing with the PC keyboard on the game's on-screen keyboard (cafeLib/stdVirKB, _root.gVKB: the profile name,
// Create Champ's names and nickname). EA's keyboard has a path for a real keyboard, realKblocalEventHandler(code,
// controllerID, ascii): 13 done, 8 back, 27 escape, 32 space, else the character's key (String.fromCharCode(ascii)).
// Nothing reaches it from outside (main's gEH.submitKeyEvent passes no ascii, and calls by name from here, tried
// 2026-12-08, never arrived), so the keyboard fetches the keys itself: menus.cpp rewrites the start of its pad handler,
// localEventHandler, to call callGF("FN2_VKBKEY") on every pad event and hand the answer's iFlag to
// realKblocalEventHandler (0: nothing). The lookup is pointed at FE_GetAutoSaveFlag (0x9FC80), whose iFlag becomes the
// next typed character as the native names its value (0xDD0E0, below). While characters wait, controller 1 clicks
// the left stick (L3, which the keyboard ignores), each click one event and so one character.
//
// menus.cpp also makes the keyboard say when it opens and closes: display()'s callGF("FE_IsOnline") is renamed
// FN2_VKBOPEN (the lookup is then pointed back at FE_IsOnline), and close()'s only Trace now calls callGF2, rewritten
// to callGF("FN2_VKBCLOSE"). While it is open the window's characters (WM_CHAR) are queued. The keys' bindings are
// held off meanwhile: controller 1 is left at rest, so a W does not move the highlight and Backspace does not leave
// the screen. A pad pressed takes over (input::UsingKeyboard), and on close what is held stays from the game until
// let go. Each character typed is said through the screen reader (speech::Say), as an edit box echoes typing; the
// add-on itself says what Backspace deletes, from the field's text. Letters go in as capitals (TypingFetch). On unless
// FN2_PC_TYPING=0 (Enabled()).
#include <atomic>
#include <chrono>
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
#include "core/speech.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace fn2 {
bool InputTrace();  // controls.cpp
namespace {
constexpr uint32_t kWmChar = 0x102;
constexpr uint32_t kIFlag = 0x2EBF2C;     // "iFlag", FE_GetAutoSaveFlag's value name
constexpr uint16_t kClick = 0x40;         // Pad::buttons: the left stick's click (L3)
constexpr int64_t kClickMs = 40;          // held, then let go as long

bool Enabled() {  // FN2_PC_TYPING=0 turns it off (read at first use, not by a static initializer)
    static const bool on = [] {
        const char* e = std::getenv("FN2_PC_TYPING");
        return !(e && *e == '0');
    }();
    return on;
}
std::atomic<bool> g_open{false};
std::atomic<bool> g_popup{false};  // a popup over the keyboard (a name refused: too short ...): keys go to it as usual
std::mutex g_lock;
std::deque<uint8_t> g_chars;     // characters typed, not yet fetched
std::atomic<int> g_fetched{-1};  // the key FE_GetAutoSaveFlag is to answer (-1: its own value)
std::atomic<bool> g_free{false};    // the online menus' keyboard (menus.cpp): any printable character, as typed
std::atomic<bool> g_secret{false};  // ... for a password: each character said as "star"
std::atomic<int64_t> g_cancel{0};  // when Escape was typed or B (the keyboard's cancel) pressed last (0: not since it opened)
// a cancel counts only just before the close: B or Backspace on an empty field (which only buzzes) must not turn a
// later DONE into a cancel
constexpr int64_t kCancelMs = 750;

int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void Say(const std::string& text) { speech::Say(text); }

// a character as a screen reader names it when typed
std::string Spoken(uint8_t c) {
    if (c == ' ') return "space";
    return std::string(1, char(c));
}

}  // namespace

// menus.cpp, opening the keyboard for its own entries (an address, an email, a password ...): every printable character
// goes in as typed (the keyboard has small letters and symbols; a profile name's capitals-only rule is the game's), and
// a password's characters are said as "star"
void TypingFree(bool free, bool secret) { g_free = free, g_secret = secret; }
// menus.cpp, its keyboard open: the next character typed (0: none), said as it goes in (Backspace: the add-on reads
// what went)
int TypingTake() {
    if (!Enabled() || !g_open || !g_free || g_popup) return 0;
    int c = 0;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        if (g_chars.empty()) return 0;
        c = g_chars.front();
        g_chars.pop_front();
    }
    if (c == 27) g_cancel = NowMs();
    if (c >= 32) Say(g_secret ? std::string("star") : Spoken(uint8_t(c)));
    return c;
}

// menus.cpp, when it closed: by its cancel (Escape, or B on the pad), not DONE or Enter
bool TypingCancelled() { return g_cancel && NowMs() - g_cancel < kCancelMs; }

// punch_input.cpp: while typing, the punch keys are letters
bool KeyboardTypingOpen() { return Enabled() && g_open; }

// menus.cpp: the keyboard said it opened or closed (its renamed callGF names)
void TypingEvent(const std::string& name) {
    if (name == "FN2_VKBOPEN") {
        {
            std::lock_guard<std::mutex> hold(g_lock);
            g_chars.clear();
        }
        g_cancel = 0;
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
    if (!Enabled() || msg != kWmChar || !g_open || g_popup || app::OverlayOpen()) return false;
    const bool repeat = (lp & (1 << 30)) != 0;
    uint8_t c = 0;
    if (wp == 13 || wp == 27) {
        if (repeat) return true;  // held from before the keyboard opened, or held on: once only
        c = uint8_t(wp);
    } else if (wp == 0x16 && g_free) {  // Ctrl+V: menus.cpp pastes
        c = 0x16;
    } else if (wp == 8 || wp == 32 || (wp >= '0' && wp <= '9') || (wp >= 'A' && wp <= 'Z') ||
               (wp >= 'a' && wp <= 'z') || (g_free && wp > 32 && wp < 127)) {
        c = uint8_t(wp);
    } else {
        return false;  // nothing the keyboard has
    }
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_chars.size() < 64) g_chars.push_back(c);
    return true;
}

// punch_input.cpp's script: a character as if typed (while the keyboard is open)
void TypingInject(uint8_t c) {
    if (!Enabled() || !g_open) return;
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_chars.size() < 64) g_chars.push_back(c);
}

// menus.cpp: the keyboard's handler asks for a typed key; FE_GetAutoSaveFlag is about to answer
void TypingFetch() {
    int c = 0;
    if (Enabled() && g_open) {
        std::lock_guard<std::mutex> hold(g_lock);
        if (!g_chars.empty()) {
            c = g_chars.front();
            g_chars.pop_front();
        }
        // letters as capitals: the keyboard greys its small letters for a profile's name (its key mask), and the
        // names show in capitals anyway
        if (c >= 'a' && c <= 'z' && !g_free) c -= 'a' - 'A';
    }
    g_fetched = c;
    if (c == 27) g_cancel = NowMs();
    if (c >= 32) Say(g_secret ? std::string("star") : Spoken(uint8_t(c)));  // Backspace: the add-on reads the field and says what went
    if (c && InputTrace()) LOGR("kbm: the on-screen keyboard takes key %d", c);
}

bool PopupShown(X86Context& ctx);  // menu_hover.cpp

// game thread, after APT's update: while the keyboard is open, whether a popup is over it. The keyboard's done()
// shows one when it refuses the name (fewer letters than it needs, or the screen's own check) and stays open under
// it; the popup takes the pad (OK is A), so the keys go back to their bindings meanwhile: Enter is A, Escape B. When
// it closes, the Enter that closed it is not A on the keyboard
void TypingFrame(X86Context& ctx) {
    if (!Enabled() || !g_open) {
        g_popup = false;
        return;
    }
    const bool up = PopupShown(ctx);
    if (up == g_popup) return;
    g_popup = up;
    if (up) {
        std::lock_guard<std::mutex> hold(g_lock);
        g_chars.clear();
    } else {
        input::SwallowHeld();
    }
    LOGR("fn2: a popup %s over the on-screen keyboard", up ? "opened" : "closed");
}

// controller 1's poll (test_pad.cpp): the keys held off while it is open, and L3 clicked while characters wait
void TypingPad(input::Pad& pad) {
    static std::atomic<int64_t> s_click{0};  // when the current click began (0: none)
    // after it closes, the key or button that closed it (Enter, A, START, B, Escape) is held off until let go: still
    // down a frame later, it pressed the popup under the keyboard too, answering it with the entry not yet taken
    static std::atomic<bool> s_held_over{false};
    if (!Enabled() || g_popup) return;
    if (!g_open) {
        if (!s_held_over) return;
        if (pad.buttons || pad.analog[0] > 0 || pad.analog[1] > 0) {
            pad.buttons = 0;
            std::memset(pad.analog, 0, sizeof(pad.analog));
            pad.lx = pad.ly = pad.rx = pad.ry = 0;
        } else {
            s_held_over = false;
        }
        return;
    }
    s_held_over = true;
    if (pad.analog[1] > 128) g_cancel = NowMs();  // B: the keyboard's cancel (its TRIANGLE: the Xbox B)
    static const bool file_pad = std::getenv("FN2_PAD_FILE") != nullptr;  // tests: their taps are the pad's
    if (input::UsingKeyboard() && !file_pad) {  // the keys' bindings held off: the characters do the typing
        pad.buttons = 0;
        std::memset(pad.analog, 0, sizeof(pad.analog));
        pad.lx = pad.ly = pad.rx = pad.ry = 0;
    }
    if (g_free) return;  // our keyboard: menus.cpp takes the characters (TypingTake), no click needed
    bool waiting;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        waiting = !g_chars.empty();
    }
    const int64_t now = NowMs();
    int64_t began = s_click;
    if (!began) {
        if (!waiting) return;
        s_click = began = now;
    }
    const int64_t t = now - began;
    if (t < kClickMs) pad.buttons |= kClick;
    else if (t >= 2 * kClickMs) s_click = 0;  // let go long enough: the next click may start
}
}  // namespace fn2

// 0xDD0E0 (thiscall: the reply, a value's name, a pointer to the value): a native names a value of its reply. For
// FE_GetAutoSaveFlag looked up as FN2_VKBKEY the value is the typed key.
namespace fn2 {
void CreateReplyValue(uint32_t name_va, uint32_t value_va);  // access_create.cpp: Create Champ's ratings
}
X86_EXTERN_FUNC(__imp__sub_000DD0E0);
X86_FUNC(sub_000DD0E0) {
    fn2::CreateReplyValue(kernel::R32(ctx.esp + 8), kernel::R32(ctx.esp + 12));
    if (fn2::g_fetched >= 0 && kernel::R32(ctx.esp + 8) == fn2::kIFlag) {
        kernel::W32(kernel::R32(ctx.esp + 12), uint32_t(fn2::g_fetched.exchange(-1)));
    }
    __imp__sub_000DD0E0(ctx, base);
}
