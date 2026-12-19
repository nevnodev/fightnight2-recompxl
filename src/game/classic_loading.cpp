// Classic loading screens: the loading screen held for a while before a fight loads, as the Xbox's disc took, so its
// music (the song's loading loop, <Song>1/2.bnk, custom tracks' Song.load1/.load2) is heard. A PC loads in about a
// second.
//
// The loading screen's script calls Apt_LoadGame (0xB90C0), which sets the front end's state [0x364A38] to 2; the front
// end's frame (0xCC3DB, a switch on the state) then starts the load with 0xCC050 (thiscall, no arguments) and draws the
// screen (0xCAF50). While the hold lasts 0xCC050 returns at once: the state stays 2, the screen is drawn and its music
// plays, and the next frame asks again.
//
// The hold: the classic_loading setting (seconds, 0 off), or a server's for its sessions (ClassicLoadingOverride, -1
// none); FN2_CLASSIC_LOADING=<seconds> for tests.
#include <chrono>
#include <cstdint>
#include <cstdlib>

#include "core/log.h"
#include "kernel/kernel.h"
#include "xdk/hle.h"

namespace fn2 {
uint32_t classic_loading = 0;  // the setting's choice: kClassicLoadingSeconds[it]
extern const char* const kClassicLoadingChoices[];
const char* const kClassicLoadingChoices[] = {"Off (as fast as the PC loads)", "10 seconds", "20 seconds",
                                              "30 seconds", nullptr};
namespace {
constexpr int kClassicLoadingSeconds[] = {0, 10, 20, 30};
int g_override = -1;
bool g_holding = false;
std::chrono::steady_clock::time_point g_since;

int HoldSeconds() {
    if (const char* e = std::getenv("FN2_CLASSIC_LOADING"); e && *e) return std::atoi(e);
    if (g_override >= 0) return g_override;
    return classic_loading < 4 ? kClassicLoadingSeconds[classic_loading] : 0;
}
}  // namespace

// a server's hold for its sessions, in seconds (0: none), or -1: the player's own setting again
void ClassicLoadingOverride(int seconds) { g_override = seconds; }
}  // namespace fn2

X86_EXTERN_FUNC(__imp__sub_000CC050);
X86_FUNC(sub_000CC050) {
    const int hold = fn2::HoldSeconds();
    if (hold > 0 && kernel::R32(0x364A38) == 2) {
        const auto now = std::chrono::steady_clock::now();
        if (!fn2::g_holding) {
            fn2::g_holding = true;
            fn2::g_since = now;
            LOGR("fn2: loading screen held %d s (classic loading)", hold);
        }
        if (now - fn2::g_since < std::chrono::seconds(hold)) {
            ctx.esp += 4;  // ret
            return;
        }
    }
    fn2::g_holding = false;
    __imp__sub_000CC050(ctx, base);
}
