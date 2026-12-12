// The game's APT menus edited as they load: every front end file comes through the RefPack decompressor 0x2301D0
// (source, destination; returns the size) into a BIGF archive of one screen (NAME.apt, NAME.const, ...). A screen we
// change is found there by its entry's name and size and a run of its bytecode, and patched before it ever runs.
// Bytecode offsets are the file's (.local/apt/aptdis.py disassembles them): Flash AVM1 with EA's opcodes; a branch's
// offset counts from the end of the instruction, its 4 bytes aligned.
//
// LAN PLAY and Quit Game (the title menu, screensfe/mainmenu.apt): the PAL menu has five rows ($1000 $1001 $1003 $1004
// $1005); the widget takes six (NTSC's third is Play Online; a seventh is not drawn or reached). The demo's row "$8"
// becomes the sixth row, its text pointed at "LAN PLAY / QUIT" (a popup: LAN PLAY or QUIT GAME); its input goes to goPlayOnline, as the GameCube's mapping has it (PAL maps none: its GC test
// is made to take the GameCube's rows). B on the title menu (its key handler returned on TRIANGLE) calls goCareer.
// The three functions are rewritten so that every choice comes through callGF names we see at the function table's
// lookup (below), and one popup serves every question, its texts pointed at ours as it is about to show (LanPopup):
//   goPlayOnline: callGF("FEA_CheckForOnlineHardware").set ? gStdPopup.show(title, text, b0 -> goOnline, b1 ->
//     goCareer) : nothing. The name is not in this release's table; we point the lookup at FEA_IsPal (set: true on
//     PAL) when a popup is wanted, else it finds nothing and .set is undefined.
//   goOnline (the first button): callGF("FEA_InitEasoApt") (not in the table either), then goPlayOnline().
//   goCareer (the second button, and B): callGF("FN2_QUIT"), then goPlayOnline().
// "NO HARDWARE" and goCareer's Trace text are the constants renamed goCareer and FN2_QUIT. Rewritten code ends in a
// Return; the bytes after it are Pop, so the stream stays walkable.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <map>
#include <mutex>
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
void TypingFetch();                              // typing.cpp: callGF("FN2_VKBKEY") looked up
void LanButton(int button);                      // below
void LanRulesHost();                             // lan_rules.cpp
bool LanRulesOpening();
bool LanRulesMode();
std::string LanRulesText();
bool LanPopup();
namespace net {                                  // netplay.cpp: a LAN session from the title menu
bool LanHost(std::string& address);              // false: the port is taken
bool LanJoin();
void LanCancel();
bool LanLinked();
}
}
extern void Speak(const char* utf8);  // access.cpp: said through the screen reader, and logged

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
// Typed keys (typing.cpp): localEventHandler (0x4F08), which every pad event reaches, began with the real keyboard's
// path (controller 254 to realKblocalEventHandler); its 26 bytes from 0x4F24 now fetch a typed key on every event,
// k = callGF("FN2_VKBKEY").iFlag (constants 0x03 'Using gapi' and 0x0F 'pair: ', debug traces, renamed), and call
// realKblocalEventHandler(k, 254, k): 0 does nothing, 13 done, 8 back, 27 escape, else the character's key. Then the
// event is handled as before.
const PatchV kVirKB[] = {
    {0x3655, {0xa2, 0x60, 0x26}, {0x59, 0xb0, 0x60}},
    {0x4f24,
     {0xae, 0xf5, 0xb5, 0xfe, 0x49, 0x12, 0x9d, 0x00, 0x0e, 0x00, 0x00, 0x00, 0xae,
      0xfa, 0xae, 0xf5, 0xa3, 0x00, 0x01, 0x1c, 0xb5, 0x03, 0xb0, 0x55, 0x76, 0x3e},
     {0xa2, 0x03, 0x5a, 0xa3, 0x36, 0x01, 0x3d,  // callGF("FN2_VKBKEY")
      0xa2, 0x0f, 0x4e,                          // .iFlag
      0x4c, 0xb5, 0xfe, 0x4d, 0xb5, 0x03, 0xb0, 0x55,  // realKblocalEventHandler(k, 254, k)
      0x59, 0x17, 0x59, 0x17, 0x59, 0x17, 0x59, 0x17}},  // nothing (PushZero, Pop)
    {0x323c, {0xa2, 0x15, 0x26, 0xa2, 0x16, 0x26},
     Body({0xa2, 0x16, 0x5a, 0xa3, 0x36, 0x01, 0x3d, 0x17,  // callGF("FN2_VKBCLOSE"), the result dropped
           0x99, 0x00, 0x00, 0x00, 0xd0, 0x00, 0x00, 0x00},  // to the end
          224)},
};

// Settings as the LAN rules screen (lan_rules.cpp): initGUI adds its rows one by one. Difficulty's addItem (0x9370,
// for the computer boxer only) adds the Widescreen row instead (its constant 0x34), relabelled GAME TYPE with
// REGULAR / HARD HITS; from the audio rows on (0x93E6: if PLATFORM == "XBOX" ...) a branch goes to the panel's start
// (0x94AB), so the rows are the game type and the fight rules
const PatchV kLanRules[] = {
    {0x9370, {0xae, 0x20, 0x5a, 0xae, 0x91, 0xb2, 0x92}, {0xae, 0x34, 0x5a, 0xae, 0x91, 0xb2, 0x92}},
    {0x93e6, {0xae, 0x67, 0xa2, 0x68, 0x49, 0x12}, {0x99, 0x00, 0xbf, 0x00, 0x00, 0x00}},
};

// the title menu's popup flow (see the top): goPlayOnline from 0x31590, goOnline's tail, goCareer's body, B's case
const PatchV kTitleLan[] = {
    {0x31590, {0xae, 0x1f, 0xa2, 0x20, 0x49, 0x12, 0x9d},
     [] {
         auto v = Body({0xa2, 0x85, 0x5a, 0xa2, 0x34, 0x3d, 0xaf, 0xac, 0x12,  // callGF(...).set, Not
                        0x9d, 0x00, 0x00, 0x66, 0x00, 0x00, 0x00,              // false: to the body's last branch
                        0x99, 0x00, 0x00, 0x00, 0x43, 0x00, 0x00, 0x00},       // to the popup's pushes
                       0x5b);
         v.push_back(0xae), v.push_back(0x91);  // its second button's function: goCareer (was null)
         return v;
     }()},
    {0x31552, {0xa2, 0x78, 0xa2, 0x79, 0xb5, 0x02, 0xb0, 0x34}, {0x59, 0xb0, 0x61, 0x76, 0x3e, 0x17, 0x17, 0x17}},
    {0x3163c, {0xa2, 0x92, 0x26, 0x59, 0xae, 0x43, 0xb2, 0x72},
     Body({0xa2, 0x92, 0x5a, 0xb0, 0x34, 0x59, 0xb0, 0x61, 0x76, 0x3e}, 17)},
    {0x311b8, {0x76, 0x3e, 0x99, 0x00, 0x07, 0x00, 0x00, 0x00}, {0x59, 0xb0, 0x91, 0x76, 0x3e, 0x17, 0x17, 0x17}},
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

// a string of ours in guest memory, one copy of each, kept for the game's life
uint32_t OurText(const std::string& s) {
    static std::mutex lock;
    static std::map<std::string, uint32_t> made;
    std::lock_guard<std::mutex> hold(lock);
    auto it = made.find(s);
    if (it != made.end()) return it->second;
    const uint32_t va = mem::AllocSystem(uint32_t(s.size()) + 1);
    std::memcpy(kernel::HostPtr(va), s.c_str(), s.size() + 1);
    return made[s] = va;
}

// a .const file's string item pointed at a string of ours (items keep file offsets, read at each use)
void PointText(uint32_t file, uint32_t item, const std::string& text) {
    const uint32_t at = file + 0x20 + item * 8;
    if (kernel::R32(at) != 1) return;
    kernel::W32(at + 4, OurText(text) - file);
}

// the title menu's .const items: the sixth row ("$8"), the popup's title, text and two buttons
constexpr uint32_t kRowItem = 0x4d, kTitleItem = 0x8c, kTextItem = 0x8b, kButton0Item = 0x8a, kButton1Item = 0x88;
uint32_t g_title_const = 0;  // the title menu's .const, as last unpacked (alive while the menu is up)
// The movie reads a string item once (at the load) and keeps it: the popup's items are IDs ($FN2POP0..3) that the text
// callback turns into buffers of ours (PopupTextSet), whose text is written as each popup is about to show
constexpr uint32_t kPopupItems[4] = {kTitleItem, kTextItem, kButton0Item, kButton1Item};
uint32_t g_popup_text[4] = {};
constexpr uint32_t kPopupTextSize = 256;
void PopupText(int i, const std::string& text) {
    if (!g_popup_text[i]) return;
    const size_t n = std::min<size_t>(text.size(), kPopupTextSize - 1);
    std::memcpy(kernel::HostPtr(g_popup_text[i]), text.data(), n);
    kernel::G<uint8_t>(g_popup_text[i] + uint32_t(n)) = 0;
}

void Edit(uint32_t big, uint32_t size) {
    if (size < 16 || kernel::R32(big) != 0x46474942) return;  // "BIGF"
    const uint32_t count = BE(big + 8);
    uint32_t e = big + 16;
    uint32_t settings = 0, apt = 0, apt_size = 0, cst = 0, cst_size = 0, opt = 0, opt_size = 0, opt_cst = 0, opt_cst_size = 0;
    uint32_t vkb = 0, vkb_size = 0, vkb_cst = 0, vkb_cst_size = 0, set_apt = 0, set_apt_size = 0;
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
        if (name == "settings.apt") set_apt = big + off, set_apt_size = len;
        if (name == "stdVirKB.apt") vkb = big + off, vkb_size = len;
        if (name == "stdVirKB.const") vkb_cst = big + off, vkb_cst_size = len;
    }
    if (vkb && vkb_size == 27313 && vkb_cst && ApplyV(vkb, kVirKB, std::size(kVirKB), "the on-screen keyboard")) {
        ReplaceText(vkb_cst, vkb_cst_size, "SETTING PNLKEYS TO ORIGINAL Y POS\n", "callGF2");
        ReplaceText(vkb_cst, vkb_cst_size, "callGF2 is deprecated!!!!!!!", "FN2_VKBCLOSE");
        ReplaceText(vkb_cst, vkb_cst_size, "FE_IsOnline", "FN2_VKBOPEN");
        ReplaceText(vkb_cst, vkb_cst_size, "Using gapi", "FN2_VKBKEY");
        ReplaceText(vkb_cst, vkb_cst_size, "pair: ", "iFlag");
        LOGR("fn2: the on-screen keyboard takes the PC keyboard");
    }
    if (apt && apt_size == 205613 && cst) {
        if (Apply(apt, kTitleMenu, std::size(kTitleMenu), "the title menu") &&
            ApplyV(apt, kTitleLan, std::size(kTitleLan), "the title menu's popups")) {
            ReplaceText(cst, cst_size, "NO HARDWARE", "goCareer");
            ReplaceText(cst, cst_size, "XXXXXXXXXXXXX career XXXXXXXXXXXXXXXX", "FN2_QUIT");
            PointText(cst, kRowItem, "$FN2LAN");  // an ID, so the menu reader hears it too (PopupTextSet)
            for (int i = 0; i < 4; i++) {
                if (!g_popup_text[i]) g_popup_text[i] = mem::AllocSystem(kPopupTextSize);
                const uint32_t at = cst + 0x20 + kPopupItems[i] * 8;
                PopupText(i, kernel::ReadCString(cst + kernel::R32(at + 4), kPopupTextSize - 1));
                PointText(cst, kPopupItems[i], "$FN2POP" + std::to_string(i));
            }
            g_title_const = cst;
            LOGR("fn2: the title menu has LAN PLAY, and Quit Game on B");
        }
    }
    if (settings) fn2::PcPageLoaded(settings);
    if (set_apt && set_apt_size == 46005 && settings && fn2::LanRulesOpening() &&
        ApplyV(set_apt, kLanRules, std::size(kLanRules), "the LAN rules screen")) {
        PointText(settings, 285, "$FN2GT");  // the Widescreen row: label, OFF, ON
        PointText(settings, 294, "$FN2GT0");
        PointText(settings, 295, "$FN2GT1");
        LOGR("fn2: the LAN rules screen shows the game type and the fight rules");
    }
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
void LanPopupPad(const input::Pad& pad);
void PcSettingsKey(input::Pad& pad) {
    LanPopupPad(pad);
    static bool was = false;
    const int x = input::kX - input::kA;
    const bool now = pad.analog[x] > 128;
    const bool paused = FightMenuShown();
    if (now && !was && paused && !app::OverlayOpen()) PcFightKey();  // the pause menu's handler opens PC Settings
    was = now;
    if (PcPageShown()) pad.analog[input::kY - input::kA] = 0;  // the rows' help is the game's rows'
}
}  // namespace fn2

// The title menu's popup (see the top). A button press (or B) names what comes next; goPlayOnline then shows it.
namespace fn2 {
namespace {
enum class Pop { None, Choice, Quit, Lan, WaitHost, WaitJoin };
Pop g_up = Pop::None;      // the popup showing
Pop g_next = Pop::None;    // what a button chose to show next
bool g_chosen = false;     // a button (or B) came before this goPlayOnline; without one, the LAN PLAY / QUIT row did
std::string g_address;     // this PC's addresses, while hosting
}  // namespace

// each poll of controller 1 (src/common/test_pad.cpp, through PcSettingsKey). The popup's texts now go through the
// text callback (PopupTextSet), so the menu reader says them and follows the highlight itself: nothing to do here.
void LanPopupPad(const input::Pad&) {}

// 0: the first button (goOnline), 1: the second (goCareer), also B on the title menu with no popup up
void LanButton(int button) {
    if (Screen() != "MAINMENU") return;
    g_chosen = true;
    switch (g_up) {
    case Pop::None: g_next = Pop::Quit; break;  // B
    case Pop::Choice: g_next = button == 0 ? Pop::Lan : Pop::Quit; break;
    case Pop::Quit:
        g_next = Pop::None;
        if (button == 0) {
            LOGR("fn2: Quit Game (the title menu)");
            app::Quit();
        }
        break;
    case Pop::Lan:
        if (button == 0) {
            g_next = Pop::None;
            LanRulesHost();  // the rules screen first; START there hosts (LanHostWait)
        } else {
            g_next = net::LanJoin() ? Pop::WaitJoin : Pop::None;
        }
        break;
    case Pop::WaitHost:
    case Pop::WaitJoin:
        if (button == 0) {
            net::LanCancel();
            g_next = Pop::None;
            Speak("LAN play cancelled.");
        } else {
            g_next = g_up;  // keep waiting: shown again
        }
        break;
    }
    g_up = Pop::None;
}

// goPlayOnline: true shows the popup, its texts set here
bool LanPopup() {
    if (Screen() != "MAINMENU" || !g_title_const) return false;
    const Pop what = g_chosen ? g_next : Pop::Choice;
    g_chosen = false;
    g_next = Pop::None;
    if (what == Pop::None || net::LanLinked()) return false;
    const char *title = "LAN PLAY", *b0 = "", *b1 = "";
    std::string text;
    switch (what) {
    case Pop::Choice:
        title = "LAN PLAY / QUIT", text = "PLAY ON YOUR NETWORK, OR QUIT THE GAME?", b0 = "LAN PLAY", b1 = "QUIT GAME";
        break;
    case Pop::Quit:
#ifdef _WIN32
        title = "QUIT", text = "UNSAVED PROGRESS WILL BE LOST. QUIT TO WINDOWS?", b0 = "YES", b1 = "NO";
#else
        title = "QUIT", text = "UNSAVED PROGRESS WILL BE LOST. QUIT THE GAME?", b0 = "YES", b1 = "NO";
#endif
        break;
    case Pop::Lan:
        text = "HOST A FIGHT ON YOUR NETWORK, OR JOIN ONE THAT IS WAITING?", b0 = "HOST", b1 = "JOIN";
        break;
    case Pop::WaitHost:
        text = "WAITING FOR A PLAYER TO JOIN. " + LanRulesText() + ".";
#ifdef _WIN32
        if (!g_address.empty()) text += " THIS PC: " + g_address;
#else
        if (!g_address.empty()) text += " THIS MAC: " + g_address;
#endif
        b0 = "CANCEL", b1 = "KEEP WAITING";
        break;
    default:
        text = "LOOKING FOR A FIGHT TO JOIN ON YOUR NETWORK.", b0 = "CANCEL", b1 = "KEEP LOOKING";
        break;
    }
    PopupText(0, title);
    PopupText(1, text);
    PopupText(2, b0);
    PopupText(3, b1);
    g_up = what;
    return true;
}

// AptCb_Text (0xCCCE0, access_hooks.cpp) is about to set a text field (obj +0x54, its string ID): the popup's four
// items are the IDs $FN2POP0..3, swapped for our buffers for the call, so each popup shows the texts LanPopup wrote.
// Returns the field's own string, to put back after the call (0: not ours).
uint32_t PopupTextSet(uint32_t obj, const char* id) {
    const char* ours = !std::strcmp(id, "$FN2LAN")   ? "LAN PLAY / QUIT"  // the sixth title row
                       : !std::strcmp(id, "$FN2GT")  ? "GAME TYPE"  // the LAN rules screen's first row
                       : !std::strcmp(id, "$FN2GT0") ? "REGULAR"
                       : !std::strcmp(id, "$FN2GT1") ? "HARD HITS"
                                                     : nullptr;
    if (ours) {
        const uint32_t own = kernel::R32(obj + 0x54);
        kernel::W32(obj + 0x54, OurText(ours));
        return own;
    }
    if (std::strncmp(id, "$FN2POP", 7) || id[7] < '0' || id[7] > '3' || id[8]) return 0;
    const int i = id[7] - '0';
    if (!g_popup_text[i]) return 0;
    const uint32_t own = kernel::R32(obj + 0x54);
    kernel::W32(obj + 0x54, g_popup_text[i]);
    return own;
}
void PopupTextDone(uint32_t obj, uint32_t own) {
    if (own) kernel::W32(obj + 0x54, own);
}

// the LAN rules were kept (lan_rules.cpp): host, the waiting popup shown at the next goPlayOnline
bool LanHostWait() {
    if (!net::LanHost(g_address)) {
        Speak("LAN play could not start: the network port is in use.");
        return false;
    }
    g_chosen = true;
    g_next = Pop::WaitHost;
    return true;
}

// the session began (netplay.cpp closes the popup): no popup up any more
void LanMenuLinked() { g_up = g_next = Pop::None, g_chosen = false; }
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
        if (name == "FN2_VKBKEY") {  // a typed key wanted: FE_GetAutoSaveFlag answers, its iFlag the key's code
            fn2::TypingFetch();
            static uint32_t own = 0;
            if (!own) {
                own = mem::AllocSystem(32);
                kernel::W32(own, own + 4);
                std::memcpy(kernel::HostPtr(own + 4), "FE_GetAutoSaveFlag", 19);
            }
            kernel::W32(ctx.esp + 4, own);
            __imp__sub_00260D54(ctx, base);
            kernel::W32(ctx.esp + 4, key);
            return;
        }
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
        if (name == "FN2_QUIT" || name == "FEA_InitEasoApt") fn2::LanButton(name == "FEA_InitEasoApt" ? 0 : 1);
        // a popup wanted: FEA_IsPal's set is true. On the LAN rules screen START's autosave question is answered
        // no the same way (FEA_IsPal has no iFlag): the screen goes back without saving to the disk
        if ((name == "FEA_CheckForOnlineHardware" && fn2::LanPopup()) ||
            (name == "FE_GetAutoSaveFlag" && fn2::LanRulesMode())) {
            static uint32_t own = 0;
            if (!own) {
                own = mem::AllocSystem(16);
                kernel::W32(own, own + 4);
                std::memcpy(kernel::HostPtr(own + 4), "FEA_IsPal", 10);
            }
            kernel::W32(ctx.esp + 4, own);
            __imp__sub_00260D54(ctx, base);
            kernel::W32(ctx.esp + 4, key);
            return;
        }
    }
    __imp__sub_00260D54(ctx, base);
}
