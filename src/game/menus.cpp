// The game's APT menus edited as they load: every front end file comes through the RefPack decompressor 0x2301D0
// (source, destination; returns the size) into a BIGF archive of one screen (NAME.apt, NAME.const, ...). A screen we
// change is found there by its entry's name and size and a run of its bytecode, and patched before it ever runs.
// Bytecode offsets are the file's (.local/apt/aptdis.py disassembles them): Flash AVM1 with EA's opcodes; a branch's
// offset counts from the end of the instruction, its 4 bytes aligned.
//
// Quit Game (the title menu, screensfe/mainmenu.apt): the PAL menu has five rows ($1000 $1001 $1003 $1004 $1005); the
// widget takes six (NTSC's sixth is Play Online). The demo's row "$8" (the string table's QUIT, in each language)
// becomes the sixth row; its input goes to goPlayOnline, as the GameCube's mapping has it (PAL maps none: its
// GC test is made to take the GameCube's rows); goPlayOnline's online hardware test is made to pass, so its own
// popup asks (the popup's title and question in mainmenu.const rewritten); its YES runs goOnline, whose first call is
// callGF("FEA_InitEasoApt"), not in this release's function table: on the title menu that call quits the game.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace fn2 {
std::string Screen();                           // screens.cpp
void AchievementsEvent(const std::string& name);  // achievements.cpp
void PcPageEnter();                               // pc_page.cpp
void PcPageLoaded(uint32_t settings_const);
void TypingEvent(const std::string& name);       // typing.cpp
}

namespace {
uint32_t BE(uint32_t va) {
    const uint32_t v = kernel::R32(va);
    return __builtin_bswap32(v);
}

struct Patch {
    uint32_t at;
    std::initializer_list<uint8_t> was, now;
};
// the title menu: file size 205613
const Patch kTitleMenu[] = {
    // menuarray[4] = $8 if DEMO_VERSION else $1005  ->  menuarray[4] = $1005; menuarray[5] = $8; branch on
    {0x312e6,
     {0xae, 0x4c, 0x5a, 0x49, 0x12, 0x9d, 0x0c, 0x00, 0x00, 0x00, 0xae, 0x45, 0xb5, 0x04, 0xa2, 0x4d, 0x4f, 0x99, 0x07,
      0x00, 0x00, 0x00, 0xae, 0x45, 0xb5, 0x04, 0xa2, 0x4e, 0x4f},
     {0xae, 0x45, 0xb5, 0x04, 0xa2, 0x4e, 0x4f, 0xae, 0x45, 0xb5, 0x05, 0xa2, 0x4d, 0x4f, 0x99, 0x00, 0x00, 0x00, 0x07,
      0x00, 0x00, 0x00, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17}},  // the branch skips the last 7 (Pop: the stream walkable)
    // the sixth row's strip: ExtraTapeM._visible = false -> 1, where the PAL and Xbox tests hide it
    {0x310f8, {0xae, 0x21, 0xa2, 0x22, 0x74, 0x4f}, {0xae, 0x21, 0xa2, 0x22, 0x5a, 0x4f}},
    {0x31164, {0xae, 0x21, 0xa2, 0x22, 0x74, 0x4f}, {0xae, 0x21, 0xa2, 0x22, 0x5a, 0x4f}},
    {0x310fe, {0xae, 0x23, 0xa2, 0x22, 0x74, 0x4f}, {0xae, 0x23, 0xa2, 0x22, 0x5a, 0x4f}},
    {0x3116a, {0xae, 0x23, 0xa2, 0x22, 0x74, 0x4f}, {0xae, 0x23, 0xa2, 0x22, 0x5a, 0x4f}},
    // the input mapping: PLATFORM == GC test -> taken (pop it; branch to the next instruction)
    {0x3134a, {0x9d, 0x00, 0x5c, 0x00, 0x00, 0x00}, {0x17, 0x99, 0x00, 0x00, 0x00, 0x00}},
    // goPlayOnline: bHaveHardware == 1 test -> taken
    {0x315e5, {0x9d, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00}, {0x17, 0x99, 0x00, 0x00, 0x00, 0x00, 0x00}},
};

// Options (screensfe/options.apt, file size 135960): "X PC SETTINGS" in its button footer. The footer's buttons are set
// by its sprite's init script (0x21028: m_crossBtn = "B,10,$19", ...); m_circleBtn (the X button: FN2 shows the PS2
// names' circle as X, triangle as B, square as Y) was ''. Its value is now the constant m_rightAnalogBtn, rewritten to
// the spec "B,40,PC SETTINGS" (the same length; the right stick's button stays unset). The press is ours (PcSettingsKey).
// A sixth menu row was tried first: shown, but Options' menu has no sixth row to move to.
struct PatchV {
    uint32_t at;
    std::vector<uint8_t> was, now;
};
// X there opens PC Settings (pc_page.cpp): Options' key handler (setLocalEventHandler(localEventHandler) at 0x2082F) is
// now callGF2, deprecated and never called, its 224 bytes from 0x2059C rewritten: if the key (its first argument,
// strFunctionName) is INPUTCODE.CIRCLE (X), callGF("FN2_PCMODE") and goSettings(); else localEventHandler(key) as
// before; both then branch to the body's end (the rest Pop, never reached). Three Trace-only constants of the block
// are the new names: CIRCLE, FN2_PCMODE, callGF2.
std::vector<uint8_t> Body(std::initializer_list<uint8_t> head, size_t size) {
    std::vector<uint8_t> v(head);
    v.resize(size, 0x17);
    return v;
}
const PatchV kOptions[] = {
    {0x21048, {0xa2, 0x08, 0xa2, 0x01, 0x1d}, {0xa2, 0x08, 0xa2, 0x15, 0x1d}},
    {0x2082f, {0xae, 0x53, 0x5a, 0xae, 0x54}, {0xae, 0x59, 0x5a, 0xae, 0x54}},
    {0x2059c, {0xa2, 0x15, 0x26, 0xa2, 0x16, 0x26},
     Body({0xae, 0x06, 0xae, 0x1f, 0xaf, 0x58, 0x49, 0x12, 0x9d, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00,  // key == CIRCLE?
           0xa2, 0x16, 0x5a, 0xb0, 0x36, 0x59, 0xb0, 0x43,                                                // callGF, goSettings
           0x99, 0x00, 0x00, 0x00, 0xc0, 0x00, 0x00, 0x00,                                                // to the end
           0xae, 0x06, 0x5a, 0xb0, 0x53,                                                                  // localEventHandler
           0x99, 0x00, 0x00, 0xb4, 0x00, 0x00, 0x00},
          224)},
};

// The on-screen keyboard (cafeLib/stdVirKB.apt, file size 27313; typing.cpp) says when it closes: close()'s only Trace
// (0x3655: PushConst 0x60 "SETTING PNLKEYS TO ORIGINAL Y POS\n", Trace) becomes PushZero, CallNamedFuncPop 0x60, the
// constant renamed "callGF2"; callGF2 (deprecated, never called; its 224 bytes from 0x323C) becomes
// callGF("FN2_VKBCLOSE") (constant 0x16, its Trace-only text renamed; 0x136 is "callGF"), then a branch to its end. It
// says when it opens through display()'s callGF("FE_IsOnline"), the constant renamed FN2_VKBOPEN (the lookup below).
const PatchV kVirKB[] = {
    {0x3655, {0xa2, 0x60, 0x26}, {0x59, 0xb0, 0x60}},
    {0x323c, {0xa2, 0x15, 0x26, 0xa2, 0x16, 0x26},
     Body({0xa2, 0x16, 0x5a, 0xa3, 0x36, 0x01, 0x3d, 0x17,  // callGF("FN2_VKBCLOSE"), the result dropped
           0x99, 0x00, 0x00, 0x00, 0xd0, 0x00, 0x00, 0x00},  // to the end
          224)},
};

bool ApplyV(uint32_t file, const PatchV* patches, size_t n, const char* what) {
    for (size_t i = 0; i < n; i++)
        for (size_t k = 0; k < patches[i].was.size(); k++)
            if (kernel::G<uint8_t>(file + patches[i].at + uint32_t(k)) != patches[i].was[k]) {
                LOGR("fn2: %s not patched: the bytes at %X are not as expected", what, patches[i].at);
                return false;
            }
    for (size_t i = 0; i < n; i++)
        for (size_t k = 0; k < patches[i].now.size(); k++) kernel::G<uint8_t>(file + patches[i].at + uint32_t(k)) = patches[i].now[k];
    return true;
}

bool Apply(uint32_t file, const Patch* patches, size_t n, const char* what) {
    for (size_t i = 0; i < n; i++) {
        size_t k = 0;
        for (uint8_t b : patches[i].was)
            if (kernel::G<uint8_t>(file + patches[i].at + uint32_t(k++)) != b) {
                LOGR("fn2: %s not patched: the bytes at %X are not as expected", what, patches[i].at);
                return false;
            }
    }
    for (size_t i = 0; i < n; i++) {
        size_t k = 0;
        for (uint8_t b : patches[i].now) kernel::G<uint8_t>(file + patches[i].at + uint32_t(k++)) = b;
    }
    return true;
}

// a NUL-ended string in a .const file replaced in place by one no longer
void ReplaceText(uint32_t file, uint32_t size, const char* from, const char* to) {
    const size_t n = std::strlen(from) + 1;
    const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(file));
    for (uint32_t i = 0; i + n <= size; i++)
        if (!std::memcmp(p + i, from, n)) {
            std::memset(kernel::HostPtr(file + i), 0, n);
            std::memcpy(kernel::HostPtr(file + i), to, std::strlen(to));
            return;
        }
    LOGR("fn2: \"%s\" not found to replace", from);
}

void Edit(uint32_t big, uint32_t size) {
    if (size < 16 || kernel::R32(big) != 0x46474942) return;  // "BIGF"
    const uint32_t count = BE(big + 8);
    uint32_t e = big + 16;
    uint32_t settings = 0, apt = 0, apt_size = 0, cst = 0, cst_size = 0, opt = 0, opt_size = 0, opt_cst = 0, opt_cst_size = 0;
    uint32_t vkb = 0, vkb_size = 0, vkb_cst = 0, vkb_cst_size = 0;
    for (uint32_t i = 0; i < count && i < 64; i++) {
        const uint32_t off = BE(e), len = BE(e + 4);
        const std::string name = kernel::ReadCString(e + 8, 64);
        e += 8 + uint32_t(name.size()) + 1;
        static const bool log = std::getenv("FN2_APT_LOG") != nullptr;  // every APT file as it loads (a test)
        if (log) LOGR("fn2: APT file %s, %u bytes", name.c_str(), len);
        if (name == "mainmenu.apt") apt = big + off, apt_size = len;
        if (name == "mainmenu.const") cst = big + off, cst_size = len;
        if (name == "options.apt") opt = big + off, opt_size = len;
        if (name == "options.const") opt_cst = big + off, opt_cst_size = len;
        if (name == "settings.const") settings = big + off;
        if (name == "stdVirKB.apt") vkb = big + off, vkb_size = len;
        if (name == "stdVirKB.const") vkb_cst = big + off, vkb_cst_size = len;
    }
    if (vkb && vkb_size == 27313 && vkb_cst && ApplyV(vkb, kVirKB, std::size(kVirKB), "the on-screen keyboard")) {
        ReplaceText(vkb_cst, vkb_cst_size, "SETTING PNLKEYS TO ORIGINAL Y POS\n", "callGF2");
        ReplaceText(vkb_cst, vkb_cst_size, "callGF2 is deprecated!!!!!!!", "FN2_VKBCLOSE");
        ReplaceText(vkb_cst, vkb_cst_size, "FE_IsOnline", "FN2_VKBOPEN");
        LOGR("fn2: the on-screen keyboard takes the PC keyboard");
    }
    if (apt && apt_size == 205613 && cst) {
        if (Apply(apt, kTitleMenu, std::size(kTitleMenu), "the title menu")) {
            ReplaceText(cst, cst_size, "WARNING!", "QUIT");
            ReplaceText(cst, cst_size, "UNSAVED DATA WILL BE LOST. WOULD YOU LIKE TO CONTINUE?",
                        "UNSAVED PROGRESS WILL BE LOST. QUIT TO WINDOWS?");
            LOGR("fn2: the title menu has Quit Game");
        }
    }
    if (settings) fn2::PcPageLoaded(settings);
    if (opt && opt_size == 135960 && opt_cst && ApplyV(opt, kOptions, std::size(kOptions), "Options")) {
        ReplaceText(opt_cst, opt_cst_size, "m_rightAnalogBtn", "B,40,PC SETUP");
        ReplaceText(opt_cst, opt_cst_size, "XXXXXXXXXXXXX SETTINGS XXXXXXXXXXXXXXXX", "CIRCLE");
        ReplaceText(opt_cst, opt_cst_size, "callGF2 is deprecated!!!!!!!", "FN2_PCMODE");
        ReplaceText(opt_cst, opt_cst_size, "From GO Settings", "callGF2");
        LOGR("fn2: Options has X PC SETTINGS");
    }
}
}  // namespace

namespace fn2 {
bool InFight();  // ultrawide.cpp
bool FightMenuShown();  // src/common/buttons.cpp
bool PcPageShown();     // pc_page.cpp
void PcFightKey();      // pc_page.cpp: X on the fight's pause menu
// X on a fight's pause menu: PC Settings in the pause menu's own Settings panel (pc_page.cpp); X on Options is Options'
// own key handler's (pc_page.cpp too). The press reaches the game: the pause menu's handler is what opens it.
void PcSettingsKey(input::Pad& pad) {
    static bool was = false;
    const int x = input::kX - input::kA;
    const bool now = pad.analog[x] > 128;
    const bool paused = FightMenuShown();
    if (now && !was && paused && !app::OverlayOpen()) PcFightKey();  // the pause menu's handler opens PC Settings
    was = now;
    if (PcPageShown()) pad.analog[input::kY - input::kA] = 0;  // the rows' help is the game's rows'
}
}  // namespace fn2

// RefPack: (source, destination), the size out
X86_EXTERN_FUNC(__imp__sub_002301D0);
X86_FUNC(sub_002301D0) {
    const uint32_t dst = kernel::R32(ctx.esp + 8);
    __imp__sub_002301D0(ctx, base);
    if (ctx.eax) Edit(dst, ctx.eax);
}

// bsearch (key, base, count, width, compare), cdecl: the APT function table's lookup by name (0xCC650's callGF)
X86_EXTERN_FUNC(__imp__sub_00260D54);
X86_FUNC(sub_00260D54) {
    if (kernel::R32(ctx.esp + 8) == 0x38F3C8) {
        const uint32_t key = kernel::R32(ctx.esp + 4);
        const std::string name = kernel::ReadCString(kernel::R32(key), 64);
        fn2::AchievementsEvent(name);
        if (name == "FN2_PCMODE") fn2::PcPageEnter();
        if (name == "FN2_VKBOPEN" || name == "FN2_VKBCLOSE") fn2::TypingEvent(name);
        if (name == "FN2_VKBOPEN") {  // the keyboard's renamed FE_IsOnline: looked up as the game's own
            static uint32_t own = 0;  // a key (a pointer to the name) and the name
            if (!own) {
                own = mem::AllocSystem(16);
                kernel::W32(own, own + 4);
                std::memcpy(kernel::HostPtr(own + 4), "FE_IsOnline", 12);
            }
            kernel::W32(ctx.esp + 4, own);
            __imp__sub_00260D54(ctx, base);
            kernel::W32(ctx.esp + 4, key);
            return;
        }
        if (name == "FEA_InitEasoApt" && fn2::Screen() == "MAINMENU") {
            LOGR("fn2: Quit Game (the title menu)");
            app::Quit();
        }
    }
    __imp__sub_00260D54(ctx, base);
}
