// The save and delete messages say "device", not "Xbox console": "Saving %1. Please don't turn off your device."
// The memory and storage messages are their own small locale file (locale/ENGLISH.loc, FRENCH.loc, GERMAN.loc: LOCH
// UTF-16 strings), loaded by 0xD67A0(path, 1) through 0x149E10 into the buffer at [0x3651AC]. After the load the
// English file's "your Xbox console." is rewritten in place (shorter, the rest of the string zeros).
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>

#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace fn2 {
namespace {
constexpr uint32_t kLocBuffer = 0x3651AC;
constexpr uint32_t kScan = 0x2000;  // the English file is 2928 bytes

std::u16string U16(const char* s) {
    std::u16string r;
    for (; *s; s++) r += char16_t(uint8_t(*s));
    return r;
}

// every UTF-16 `from` in [at, at + n) becomes `to` (no longer), the rest up to the old end zeros
int Rewrite(uint32_t at, uint32_t n, const std::u16string& from, const std::u16string& to) {
    int count = 0;
    const uint32_t len = uint32_t(from.size() * 2);
    for (uint32_t p = at; p + len <= at + n; p += 2) {
        if (std::memcmp(kernel::HostPtr(p), from.data(), len) != 0) continue;
        std::memset(kernel::HostPtr(p), 0, len);
        std::memcpy(kernel::HostPtr(p), to.data(), to.size() * 2);
        p += len - 2;
        count++;
    }
    return count;
}
}  // namespace
}  // namespace fn2

X86_EXTERN_FUNC(__imp__sub_000D67A0);
X86_FUNC(sub_000D67A0) {
    std::string path;
    for (uint32_t p = kernel::R32(ctx.esp + 4); p && path.size() < 64; p++) {
        const char c = char(kernel::G<uint8_t>(p));
        if (!c) break;
        path += char(std::tolower(static_cast<unsigned char>(c)));
    }
    __imp__sub_000D67A0(ctx, base);
    const uint32_t buf = kernel::R32(fn2::kLocBuffer);
    if (path.find("english.loc") == std::string::npos || !buf) return;
    uint32_t n = 0;
    while (n < fn2::kScan && mem::IsCommitted(buf + n)) n += 0x1000 - ((buf + n) & 0xFFF);
    n = std::min(n, fn2::kScan);
    const int count = fn2::Rewrite(buf, n, fn2::U16("your Xbox console."), fn2::U16("your device."));
    LOGR("fn2: the save messages say \"your device\" (%d of them)", count);
}

// Saves take 4 seconds on the Xbox and almost nothing on a PC. Two timers make up the 4 (the Xbox rule that a save
// message stays up long enough to read), both cut here; the files are written as soon as the save starts either way.
// 1. The storage worker (the message queue object 0x198B41 makes, thread 0x198698) holds each operation's result for
//    a minimum time: [0x391F38] seconds, set to 3 by 0x198B41, times 1000 into a countdown at 0x19AEF4 (and two more
//    places). Set to 0 the result comes the next frame.
// 2. The storage manager's vtable+0x0C (0xD4500) gives the popup's default button; a negative one -n makes
//    m_stdPopup.showStorageEx close it after n seconds (setInterval(_resetTimer, -1000 * n), and _resetTimer calls
//    FE_StorageResetTimer, which marks the step done). "Saving..." is -3 and "Save Complete." -1; every timed message
//    here lasts 1 second (the shortest the popup can do), so a screen reader still has time to say them.
// A save went from about 4 seconds to 2.
X86_EXTERN_FUNC(__imp__sub_00198B41);
X86_FUNC(sub_00198B41) {
    __imp__sub_00198B41(ctx, base);
    if (kernel::R32(0x391F38) == 3) {
        kernel::W32(0x391F38, 0);
        LOGR("fn2: saves without the Xbox's 3-second minimum");
    }
}

X86_EXTERN_FUNC(__imp__sub_000D4500);
X86_FUNC(sub_000D4500) {
    __imp__sub_000D4500(ctx, base);
    if (int8_t(ctx.eax & 0xFF) < -1) ctx.eax = (ctx.eax & ~0xFFu) | 0xFFu;
}

// The storage object's constructor (0x14BFE0) sleeps 1 second, every time: a 1.04 s freeze at boot when the save
// messages load (0xD67A0 -> 0x14C110 -> 0x14BFE0), and again wherever the game makes one. Its call of the game's
// Sleep wrapper (0x234320, cdecl, Sleep(ms) with alertable 1) from 0x14C04B is skipped.
X86_EXTERN_FUNC(__imp__sub_00234320);
X86_FUNC(sub_00234320) {
    if (kernel::R32(ctx.esp) == 0x14C050 && kernel::R32(ctx.esp + 4) == 1000) {
        ctx.eax = 0;
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_00234320(ctx, base);
}
