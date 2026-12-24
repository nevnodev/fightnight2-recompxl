// Create Champ's head and build screens for the screen reader: the game's own slider steps, which say the new values
// (access_menu.cpp, MenuSlider).
// - sub_000CEE10 is the stick edit of the 3D boxer: the four stick axes, each read from the pad's +0x7C (left X), +0x80
//   (left Y), +0x84 (right X), +0x88 (right Y) and stepped by sub_000CEDA0, change the zone's four sliders through
//   sub_000CE980 (a value 0..100 by a step: true if it changed), called in one order in every head zone (left Y, left
//   X, right Y, then right X at the shared tails 0x0CF15B and 0x0CF1C6), so where it returns to says which slider.
// - The build zone (11) gives muscle (left X) and fat (right X), both 0..100, to sub_000CEBB0 (0x0CF655).
#include <cstdint>
#include <cstring>

#include "game/access.h"
#include "kernel/kernel.h"

namespace {
int HeadSlider(uint32_t ret) {
    switch (ret) {
        case 0x0CF163: case 0x0CF1D3: return 2;  // right X
        case 0x0CF106: case 0x0CF180: case 0x0CF1F4: case 0x0CF252:
        case 0x0CF2BD: case 0x0CF31F: case 0x0CF386: case 0x0CF3EC: return 1;  // left Y
        case 0x0CF123: case 0x0CF199: case 0x0CF20D: case 0x0CF26F:
        case 0x0CF2D6: case 0x0CF338: case 0x0CF3A3: case 0x0CF409: return 0;  // left X
        case 0x0CF142: case 0x0CF1B6: case 0x0CF22C: case 0x0CF28E:
        case 0x0CF2F5: case 0x0CF357: case 0x0CF3C2: case 0x0CF428: return 3;  // right Y
    }
    return -1;
}
}  // namespace

X86_EXTERN_FUNC(__imp__sub_000CE980);
X86_FUNC(sub_000CE980) {
    if (!fn2::access::On()) return __imp__sub_000CE980(ctx, base);
    const int which = HeadSlider(kernel::R32(ctx.esp));
    const uint32_t value = kernel::R32(ctx.esp + 4);
    __imp__sub_000CE980(ctx, base);
    if (which >= 0 && (ctx.eax & 0xFF)) MenuSlider(which, int16_t(kernel::R16(value)));
}

X86_EXTERN_FUNC(__imp__sub_000CEBB0);
X86_FUNC(sub_000CEBB0) {
    if (!fn2::access::On() || kernel::R32(ctx.esp) != 0x0CF65A) return __imp__sub_000CEBB0(ctx, base);
    static int muscle = -1, fat = -1;
    const int m = int16_t(kernel::R16(ctx.esp + 4)), f = int16_t(kernel::R16(ctx.esp + 8));
    __imp__sub_000CEBB0(ctx, base);
    if (m != muscle) MenuSlider(4, m);
    if (f != fat) MenuSlider(5, f);
    muscle = m, fat = f;
}

// ---- Create Champ's ratings: the bars carry no text. FEA_CreateBoxer_LoadRatings (sub_000B17F0, when the screen opens)
// hands the script every rating (iPower .. iCuts), its limits (minPow, maxPow ..) and the points to spend
// (availablePts), each set as a member of its answer by sub_000DD0E0(?, name, &value); they are kept here, and each
// step of a bar (the script's AdjustRatingBar, by 1) is followed from its sound (access_menu.cpp) ----
namespace {
const char* const kRateNames[8][3] = {
    {"iPower", "minPow", "maxPow"},       {"iSpeed", "minSpeed", "maxSpeed"}, {"iAgility", "minAgility", "maxAgility"},
    {"iStamina", "minStamina", "maxStamina"}, {"iChin", "minChin", "maxChin"},   {"iBody", "minBody", "maxBody"},
    {"iHeart", "minHeart", "maxHeart"},   {"iCuts", "minCut", "maxCut"}};
int g_rate[8][3];
int g_rate_known;
bool g_in_load;
}  // namespace

namespace fn2 {
// a rating's value and limits as the screen was given them; false before the screen loaded them
bool CreateRating(int row, int* value, int* lo, int* hi) {
    if (row < 0 || row >= 8 || g_rate_known != 0xFFFFFF) return false;
    *value = g_rate[row][0], *lo = g_rate[row][1], *hi = g_rate[row][2];
    return true;
}
void CreateRatingSet(int row, int value) {
    if (row >= 0 && row < 8) g_rate[row][0] = value;
}
}  // namespace fn2

X86_EXTERN_FUNC(__imp__sub_000B17F0);
X86_FUNC(sub_000B17F0) {
    if (!fn2::access::On()) return __imp__sub_000B17F0(ctx, base);
    g_rate_known = 0;
    g_in_load = true;
    __imp__sub_000B17F0(ctx, base);
    g_in_load = false;
}

// typing.cpp's hook of sub_000DD0E0 (a native names a value of its reply) passes each one here
namespace fn2 {
void CreateReplyValue(uint32_t name_va, uint32_t value_va) {
    if (!g_in_load) return;
    char name[16];
    int n = 0;
    for (; n < 15; n++) {
        const uint8_t c = kernel::G<uint8_t>(name_va + n);
        if (!c) break;
        name[n] = char(c);
    }
    name[n] = 0;
    for (int r = 0; r < 8; r++)
        for (int k = 0; k < 3; k++)
            if (!std::strcmp(name, kRateNames[r][k])) {
                g_rate[r][k] = int16_t(kernel::R16(value_va));  // shorts, some read as the low half of a dword
                g_rate_known |= 1 << (r * 3 + k);
            }
}
}  // namespace fn2
