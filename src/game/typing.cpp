// Typing with the PC keyboard on the game's on-screen keyboard (cafeLib/stdVirKB, _root.gVKB: the profile name,
// Create Champ's names and nickname). EA's keyboard already takes a real keyboard: its localEventHandler(code,
// controllerID, ascii) hands controller 254 to realKblocalEventHandler, where 13 is done, 8 back, 27 escape, 32 a space,
// and any other code types String.fromCharCode(ascii) when one of its key sets has that character. The Xbox build never
// sends one, so keys reached it only as the pad's buttons (Enter as A, Backspace as B ...).
//
// menus.cpp edits the keyboard's movie as it loads so that it says when it opens and closes: display()'s
// callGF("FE_IsOnline") is renamed FN2_VKBOPEN (the function table's lookup is then pointed back at FE_IsOnline), and
// close()'s only Trace now calls callGF2, rewritten to callGF("FN2_VKBCLOSE"). While it is open the window's characters
// (WM_CHAR) are queued and sent from controller 1's poll, on the game's thread, through the game's own call of an
// ActionScript function by name (0x19EDF0, cdecl: the name, 0, 0, the argument count, then each argument as a string,
// as 0xBB300 calls gSM.changeMemcardScreen). The keys' bindings are held off meanwhile: while the keyboard plays,
// controller 1 is left at rest, so a W does not move the highlight and Backspace does not leave the screen. A pad
// pressed takes over (input::UsingKeyboard), and on close what is held stays from the game until let go.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>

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
constexpr int kVkbController = 254;  // the keyboard's own id for a real keyboard's events

std::atomic<bool> g_open{false};
std::mutex g_lock;
std::deque<uint8_t> g_chars;  // characters typed, not yet sent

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
    if (msg != kWmChar || !g_open || app::OverlayOpen()) return false;
    const bool repeat = (lp & (1 << 30)) != 0;
    uint8_t c = 0;
    if (wp == 13 || wp == 27) {
        if (repeat) return true;  // held from before the keyboard opened, or held on: once only
        c = uint8_t(wp);
    } else if (wp == 8 || (wp >= 32 && wp < 127)) {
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
    if (!g_open) return;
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
    if (!g_buf) g_buf = mem::AllocSystem(96);
    X86Context& ctx = kernel::CurrentContext();
    const uint32_t name = Put(0, "gVKB.localEventHandler");
    char id[8];
    std::snprintf(id, sizeof(id), "%d", kVkbController);
    for (uint8_t c : chars) {
        if (!g_open) break;  // Enter or Escape closed it
        char code[8];
        std::snprintf(code, sizeof(code), "%u", unsigned(c));
        const uint32_t a_code = Put(32, code), a_id = Put(48, id), a_ascii = Put(64, code);
        kernel::CallGuest(ctx, kCallAs, {name, 0, 0, 3, a_code, a_id, a_ascii});
    }
}
}  // namespace fn2
