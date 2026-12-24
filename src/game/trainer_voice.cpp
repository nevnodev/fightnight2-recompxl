// The gym trainer's voice (My Gym's lessons, the speech bank tg*.big, its "Intercom"): the speech manager plays it on
// its second speech stream and, when that is set up (0x195E47: not game type 2, and the check at [vtable+0x28]), places
// that stream at 315 degrees with the sound library's azimuth call, sub_00239AF4(stream, -1 for every channel,
// degrees). 315 is the front left speaker, which is where the Xbox plays him (the owner, 2026-12-24: the PS2 has him on
// both sides; fight commentary is in the centre). Here he is at 0 degrees, the front centre, as commentary is.
// FN2_TRAINER_DEGREES (tests): another angle; "log" logs every azimuth call and its caller.
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "core/log.h"
#include "kernel/kernel.h"

X86_EXTERN_FUNC(__imp__sub_00239AF4);
X86_FUNC(sub_00239AF4) {
    static const char* const test = std::getenv("FN2_TRAINER_DEGREES");
    const uint32_t ret = kernel::R32(ctx.esp);
    if (test && !std::strcmp(test, "log")) {
        float deg;
        const uint32_t bits = kernel::R32(ctx.esp + 12);
        std::memcpy(&deg, &bits, 4);
        LOGR("fn2: azimuth %.1f degrees, stream %08X channel %d, from %06X", deg, kernel::R32(ctx.esp + 4),
             int32_t(kernel::R32(ctx.esp + 8)), ret - 5);
    }
    if (ret == 0x195E81) {
        const float deg = test && *test && std::strcmp(test, "log") ? float(std::atof(test)) : 0.0f;
        uint32_t bits;
        std::memcpy(&bits, &deg, 4);
        kernel::W32(ctx.esp + 12, bits);
    }
    __imp__sub_00239AF4(ctx, base);
}
