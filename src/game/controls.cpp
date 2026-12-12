// The controller configurations (My Corner > Options > Controls, CONFIG 1 to 6) as the fight reads them, for the
// keyboard's punch keys (src/common/punch_input.cpp), and a trace of the punches the game makes of controller 1.
//
// The game's own reader is 0x165C10(port) on the options object 0x37FFD0 (FINDINGS.md "Controls"): in a career
// (game mode [+0xCE4] 4) the career profile's config; otherwise the profile signed in on that controller, if any, else
// the controller's own config at [+0xD0C + port*4]. Values 0-5 are CONFIG 1-6.
//
// FN2_INPUT_TRACE=1 (on by itself with FN2_MOUSE_FILE): after the game turns controller 1's buttons and sticks into
// its fight actions (0x11C00, once a step), each change of the action word is logged as "kbm: actions ..." with the
// punches named, so a test can read which punch a key or a mouse stroke made.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace fn2 {
namespace {
constexpr uint32_t kOptions = 0x37FFD0;     // the options and profiles object (0x1659B0 returns it)
constexpr uint32_t kGameMode = kOptions + 0xCE4;
constexpr uint32_t kCurProfile = kOptions + 0xCBC;  // u16
constexpr uint32_t kProfiles = kOptions + 0xD68, kProfileSize = 0x38EC, kProfileConfig = 0x3890;
constexpr uint32_t kPortProfile = kOptions + 0xD1C;  // int per port, -1 none
constexpr uint32_t kSignedIn = kOptions + 0xC70;     // byte per profile
constexpr uint32_t kPortConfig = kOptions + 0xD0C;   // int per port

bool Readable(uint32_t a) { return mem::IsCommitted(a) && mem::IsCommitted(a + 3); }

uint32_t ProfileConfig(uint32_t profile) {
    const uint32_t a = kProfiles + profile * kProfileSize + kProfileConfig;
    return Readable(a) ? kernel::R32(a) : 0;
}
}  // namespace

// CONFIG 1-6 as 0-5 for controller `port` (0-3), as 0x165C10 reads it; -1 before the options object is there
int ControllerConfig(int port) {
    if (port < 0 || port > 3 || !Readable(kOptions) || !Readable(kPortConfig + 12)) return -1;
    uint32_t c;
    if (kernel::R32(kGameMode) == 4) {
        c = ProfileConfig(kernel::G<uint16_t>(kCurProfile));
    } else {
        const int32_t p = int32_t(kernel::R32(kPortProfile + port * 4));
        if (p >= 0 && p < 4 && kernel::G<uint8_t>(kSignedIn + p) == 1) c = ProfileConfig(uint32_t(p));
        else c = kernel::R32(kPortConfig + port * 4);
    }
    return c < 6 ? int(c) : -1;
}

// tests (FN2_MOUSE_FILE's "config"): controller `port`'s own configuration, as Controls would set it (a profile
// signed in on it, or a career, still wins, as in the game)
void SetControllerConfig(int port, int config) {
    if (port < 0 || port > 3 || config < 0 || config > 5 || !Readable(kPortConfig + 12)) return;
    kernel::W32(kPortConfig + port * 4, uint32_t(config));
}

// the action word's bits (0x11C00, 0x113E0; the punch table 0x2D4B30): the six punches, their second form (the same
// table's +0x1C column: the stick's wound-up haymaker, or with block held a parry), and the rest
std::string ActionNames(uint32_t a) {
    static const std::pair<uint32_t, const char*> kNames[] = {
        {0x02, "left-straight"}, {0x04, "right-straight"}, {0x08, "left-hook"}, {0x10, "right-hook"},
        {0x20, "left-uppercut"}, {0x40, "right-uppercut"}, {0x01, "stick-up"}, {0x80, "dpad-flick"},
        {0x100, "stick-out"}, {0x200, "stick-punch-table"}, {0x400, "signature"}, {0x800, "illegal"},
        {0x1000, "guard"}, {0x2000, "taunt"}, {0x4000, "lean"}, {0x38000, "clinch"},
        {0x40000, "ALT:stick-up"}, {0x80000, "ALT:left-straight"}, {0x100000, "ALT:right-straight"},
        {0x200000, "ALT:left-hook"}, {0x400000, "ALT:right-hook"}, {0x800000, "ALT:left-uppercut"},
        {0x1000000, "ALT:right-uppercut"}};
    std::string s;
    for (const auto& [bit, name] : kNames)
        if ((a & bit) == bit) {
            if (!s.empty()) s += ' ';
            s += name;
        }
    return s;
}

std::atomic<uint32_t> g_fight_steps{0};  // 0x11C00 calls for controller 1: the fight is taking input

// punch_input.cpp's script waits for the fight's input step to run
uint32_t FightInputSteps() { return g_fight_steps.load(); }

bool InputTrace() {
    static const bool on = [] {
        const char* t = std::getenv("FN2_INPUT_TRACE");
        const char* m = std::getenv("FN2_MOUSE_FILE");
        return !(t && *t == '0') || (m && *m);  // on in test builds while keyboard play is tuned
    }();
    return on;
}
}  // namespace fn2

// the fight's per-controller input step: ecx the input object (0x58 bytes a controller from +0), the controller's
// index on the stack; the action word at +0x1C
X86_EXTERN_FUNC(__imp__sub_00011C00);
X86_FUNC(sub_00011C00) {
    const uint32_t self = ctx.ecx, port = kernel::R32(ctx.esp + 4);
    __imp__sub_00011C00(ctx, base);
    if (port == 0) fn2::g_fight_steps++;
    static uint32_t seen = 0;
    if (fn2::InputTrace() && port < 4 && !(seen & (1u << port))) {
        seen |= 1u << port;
        LOGR("kbm: fight input step for controller %u (input object %08X), config %d", port + 1, self,
             fn2::ControllerConfig(int(port)) + 1);
    }
    if (!fn2::InputTrace() || port != 0) return;
    static uint32_t last = 0;
    const uint32_t slot = self + port * 0x58;
    if (std::getenv("FN2_SLOT_TRACE")) {  // the whole slot on each change (research)
        static uint32_t prev[32] = {};
        uint32_t now[32];
        for (int i = 0; i < 32; i++) now[i] = kernel::R32(slot + i * 4);
        if (std::memcmp(now, prev, sizeof now)) {
            std::memcpy(prev, now, sizeof now);
            char line[32 * 9 + 1];
            for (int i = 0; i < 32; i++) std::snprintf(line + i * 9, 10, "%08x ", now[i]);
            LOGR("kbm: slot %s", line);
        }
    }
    const uint32_t actions = kernel::R32(slot + 0x1C);
    if (actions == last) return;
    last = actions;
    // +0x6C: the wind-up (0 to 1) the recognizer keeps for a hook or uppercut, 1 for a haymaker (punch_input.cpp)
    LOGR("kbm: actions %08x config %d [%s] stick mag %d ang %d wind-up %.2f", actions, fn2::ControllerConfig(0),
         fn2::ActionNames(actions).c_str(), int32_t(kernel::R32(slot + 0x48)), int32_t(kernel::R32(slot + 0x44)),
         double(kernel::G<float>(slot + 0x6C)));
}
