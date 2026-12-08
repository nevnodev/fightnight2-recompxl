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
