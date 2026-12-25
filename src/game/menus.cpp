// The game's APT menus edited as they load: every front end file comes through the RefPack decompressor 0x2301D0
// (source, destination; returns the size) into a BIGF archive of one screen (NAME.apt, NAME.const, ...). A screen we
// change is found there by its entry's name and size and a run of its bytecode, and patched before it ever runs.
// Bytecode offsets are the file's (.local/apt/aptdis.py disassembles them): Flash AVM1 with EA's opcodes; a branch's
// offset counts from the end of the instruction, its 4 bytes aligned.
//
// Now: the sixth row reads QUIT GAME (goPlayOnline with no button before it asks the quit question), and NETPLAY is
// GAME MODES' fourth row (GameModesRow below), which opens the NETPLAY menu at the title. What follows is the history.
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
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace fn2 {
bool KbLoadingOwn();  // the online menus are loading their own keyboard (below)
bool OwnMenus();  // menu_layer.cpp
std::string Screen();                           // screens.cpp
void AchievementsEvent(const std::string& name);  // achievements.cpp
void PcPageEnter();                               // pc_page.cpp
void PcPageLoaded(uint32_t settings_const);
void CustomTracksScreens(uint32_t big, uint32_t size);  // custom_tracks_screen.cpp
void CustomTracksScreenEnter();
void TypingEvent(const std::string& name);       // typing.cpp
void TypingFetch();                              // typing.cpp: callGF("FN2_VKBKEY") looked up
void TypingFree(bool free, bool secret);         // typing.cpp: our entries take any character (a password's said "star")
void TypingInject(uint8_t c);                    // typing.cpp: a character as if typed on the on-screen keyboard
bool TypingCancelled();                          // typing.cpp: the keyboard closed by its cancel
int TypingTake();                                // typing.cpp: a character typed for our keyboard (0: none)
bool PopupShown(X86Context& ctx);                // menu_hover.cpp: a popup is up
void LanButton(int button);                      // below
void ServerTracksSync(const std::string& host, uint16_t port, bool on);  // server_tracks.cpp
std::string ServerTracksNote();
void ServerTracksLeave();  // the server left: its songs no longer used
void ServerTracksSignedIn(bool random);  // signed in there: its songs (downloaded at connect) played from now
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
extern void MenuOwnShown(const char* focus);     // access_menu.cpp: our menu is about to show and says itself
extern void MenuPopupShown();                    // access_menu.cpp: a popup of ours is about to show
extern void MenuMuteNextScreen(const char* id);  // access_menu.cpp: the title's name not read as NETPLAY opens there
extern void MenuQuiet(int ms);                   // access_menu.cpp: the texts drawn for that long not read
extern void MenuDropPending();                   // access_menu.cpp: the texts it was gathering dropped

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
// init() (0x5149) ends with _root.gVKB.initVirKB(); in the copy the online menus load (menus.cpp KbTick) it becomes
// m_refGblKeyEvent = gEH (constants 0x2D and 0x124), so that keyboard has the pad. Only there (KbLoadingOwn, as the
// file is unpacked for that load): the game's own keyboard given gEH this way restored it on closing, and the next A
// on a name field opened nothing (Create Champ's last name after the first, NevEd 2026-12-24).
const PatchV kVirKBPad[] = {
    {0x519b, {0x59, 0xae, 0xe6, 0xaf, 0xf3, 0xb2, 0xf4}, {0xa2, 0x2d, 0xa3, 0x24, 0x01, 0x1c, 0x1d}},
};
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
    // A (ADVANCE, CROSS) in localEventHandler: playSound("confirm"), _SaveSettings() and back to the screen before.
    // The rules screen is where the host waits, so A plays "error" and the handler ends (a branch to its end, 0x9237)
    {0x8fa8, {0xa2, 0x4c, 0x5a, 0xb0, 0x43, 0x59, 0xb0, 0x4d, 0xa2, 0x4e, 0x41, 0xa2},
     {0xa2, 0x64, 0x5a, 0xb0, 0x43, 0x99, 0x00, 0x00, 0x83, 0x02, 0x00, 0x00}},
};

// the title menu's popup flow (see the top): goPlayOnline from 0x31590, goOnline's tail, goCareer's body, B's case
// Real menus for online play (online-menus): callGF2 in the title movie (deprecated, never called; its 224 bytes
// from 0x30FE0) shows rows of ours in the title menu, the widget that shows the title's own rows (cafeLib stdMenu,
// up to 9 rows): callGF2(count) does _root_gFM.clearAllItems(); m_mainMenu.m_refFM = _root_gFM; arr = the nine row
// constants (debug-trace texts pointed at the IDs $FN2M0..8; its title's at $FN2MT, swapped for our texts as they are
// set: PopupTextSet); arr.length = Number(count); m_mainMenu.show(arr, title); every row's A goes to goOnline
// (callGF("FEA_InitEasoApt"): LanButton(0), the row asked of gFM.getSelectedIndex()); rows up to the count are
// enabled and the rest disabled, which the focus manager skips (arr.length does not shorten the list);
// gFM.selectItem(m_mainMenu["menuitem" + row]): callGF2(count, the row to highlight). initGUI() puts the title's own rows back. Strings passed in from outside
// (0x19EDF0's arguments) crash split and the menu's text lookups, so the rows are the movie's own constants.
constexpr uint32_t kMenuRowItems[9] = {3, 21, 22, 105, 113, 126, 131, 148, 150};
constexpr uint32_t kMenuTitleItem = 152;
const PatchV kTitleMenus[] = {
    {0x30fe0, {0xa2, 0x15, 0x26, 0xa2, 0x16, 0x26},
     Body({0x59, 0xae, 0x50, 0xb2, 0x51, 0xae, 0x43, 0xa2, 0x53, 0xae, 0x50, 0x4f, 0xa2, 0x08, 0xa2, 0x96, 0xa2, 0x94,
           0xa2, 0x83, 0xa2, 0x7e, 0xa2, 0x71, 0xa2, 0x69, 0xa2, 0x16, 0xa2, 0x15, 0xa2, 0x03, 0xb5, 0x09, 0x42, 0x3c,
           0xae, 0x08, 0xa2, 0x0c, 0xae, 0x06, 0x4a, 0x4f, 0xa2, 0x98, 0xae, 0x08, 0xb5, 0x02, 0xae, 0x43, 0xb2, 0x4f,
           0xa2, 0x0b, 0x59, 0x3c, 0xae, 0x0b, 0xb5, 0x09, 0x48, 0x12, 0x9d, 0x00, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00,
           0xae, 0x89, 0xae, 0x2c, 0xaf, 0x57, 0xb5, 0x02, 0xae, 0x43, 0xa2, 0x54, 0xae, 0x0b, 0x47, 0x4e, 0xb2, 0x3a,
           0xae, 0x0b, 0xae, 0x06, 0x4a, 0x48, 0x12, 0x9d, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x59, 0xae, 0x43, 0xa2,
           0x54, 0xae, 0x0b, 0x47, 0x4e, 0xb2, 0x55, 0x99, 0x0b, 0x00, 0x00, 0x00, 0x59, 0xae, 0x43, 0xa2, 0x54, 0xae,
           0x0b, 0x47, 0x4e, 0xb2, 0x6a, 0xa2, 0x0b, 0xae, 0x0b, 0x50, 0x1d, 0x99, 0x00, 0x00, 0xaa, 0xff, 0xff, 0xff,
           0xae, 0x43, 0xa2, 0x54, 0xae, 0x11, 0x47, 0x4e, 0x5a, 0xae, 0x2f, 0xb2, 0x63, 0x76, 0x3e},
          224)},
};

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

// GAME MODES (screensfe/gamemodes.apt, file size 135136): a fourth row, NETPLAY. Its rows are the Menu Editor clip's
// load script (0x20D90): m_arrItems = [] and then three SetMembers ($4703 $4701 $4704). Those 24 bytes from 0x20DA1 are
// now m_arrItems = [$4703, $4701, $4704, "$FN2NET"] by InitArray, the new ID a PushString whose operand (an offset
// from the file, as the file's own) points at a string of ours; a branch skips the rest (Pop). The menu draws nine.
// A on it is ours (GameModesTick): B is pressed for the player, and at the title the NETPLAY menu opens.
bool GameModesRow(uint32_t apt) {
    const uint32_t ptr = OurText("$FN2NET") - apt;
    const PatchV p[] = {{0x20da1,
                         {0xa2, 0x02, 0x59, 0x42, 0x1d, 0xae, 0x02, 0x59, 0xa2, 0x03, 0x4f, 0xae, 0x02, 0x5a, 0xa2, 0x04, 0x4f,
                          0xae, 0x02, 0xb5, 0x02, 0xa2, 0x05, 0x4f},
                         {0xa2, 0x02, 0xa1, uint8_t(ptr), uint8_t(ptr >> 8), uint8_t(ptr >> 16), uint8_t(ptr >> 24), 0xa2, 0x05,
                          0xa2, 0x04, 0xa2, 0x03, 0xb5, 0x04, 0x42, 0x1d, 0x99, 0x00, 0x01, 0x00, 0x00, 0x00, 0x17}}};
    return ApplyV(apt, p, 1, "GAME MODES");
}

void Edit(uint32_t big, uint32_t size) {
    if (size < 16 || kernel::R32(big) != 0x46474942) return;  // "BIGF"
    const uint32_t count = BE(big + 8);
    uint32_t e = big + 16;
    uint32_t settings = 0, apt = 0, apt_size = 0, cst = 0, cst_size = 0, opt = 0, opt_size = 0, opt_cst = 0, opt_cst_size = 0;
    uint32_t vkb = 0, vkb_size = 0, vkb_cst = 0, vkb_cst_size = 0, set_apt = 0, set_apt_size = 0, gm = 0, gm_size = 0;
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
        if (name == "gamemodes.apt") gm = big + off, gm_size = len;
        if (name == "stdVirKB.const") vkb_cst = big + off, vkb_cst_size = len;
    }
    // the pad's handler only in the copy the online menus load (KbLoadingOwn): the game's own keyboard, loaded on its
    // own, keeps none (see kVirKBPad)
    if (vkb && vkb_size == 27313 && fn2::KbLoadingOwn()) ApplyV(vkb, kVirKBPad, 1, "the online menus' keyboard");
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
            ApplyV(apt, kTitleLan, std::size(kTitleLan), "the title menu's popups") &&
            ApplyV(apt, kTitleMenus, std::size(kTitleMenus), "the title menu's online menus")) {
            for (int i = 0; i < 9; i++) PointText(cst, kMenuRowItems[i], "$FN2M" + std::to_string(i));
            PointText(cst, kMenuTitleItem, "$FN2MT");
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
    if (gm && gm_size == 135136 && !fn2::OwnMenus() && GameModesRow(gm)) LOGR("fn2: GAME MODES has NETPLAY");
    if (settings) fn2::PcPageLoaded(settings);
    fn2::CustomTracksScreens(big, size);  // My Corner's CUSTOM TRACKS row, the EA TRAX screen in its mode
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
void LanPopupPad(input::Pad& pad);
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
// The sixth row's popup offers ONLINE or LAN PLAY / QUIT. ONLINE goes through the saved servers (servers.txt beside the
// game: "address<TAB>name" a line, the name the server gave when it was added), or adds one by its address; then HOST
// (the LAN rules screen, then a code from the server to give the other player) or JOIN (the code typed in). Typing
// happens in the popup itself: the PC keyboard types, and a controller picks each character with the d-pad (up and
// down change it, right goes on to the next, left erases). The popup is shown again as its text changes (LanPopupTick,
// each title-menu frame), a moment after typing stops; each character is said as it is typed.
//
// Accounts (the server's protocol 3): after the server answers, a saved login pass signs in at once (RESUME). Without
// one the player types their email: a known one ("welcome back") asks for the FN code, a new one for a nickname, then
// the server emails the FN code to type in. An FN code left empty offers a new one by email. servers.txt keeps, per
// server, its name, the email, the login pass and the server's key (a changed key is refused); device_id.txt beside
// the game is this copy's device ID (the server asks for the FN code again on another device or far from home).
namespace fn2 {
uint32_t LanCallAS(X86Context& ctx, const char* fn, const char* path);  // lan_rules.cpp
namespace net {
bool OnlineInfo(const std::string& server, const std::string& key);
std::string OnlineServerKey();
int OnlineFlags();
int OnlineClassic();  // INFO3_R's classic loading seconds
int OnlineFlags2();   // INFO3_R's second flags: 1 a MORE menu, 2 the server's own tracks
bool CopyText(const std::string& text);
std::string PasteText();
bool OnlineAsk(const std::string& server, uint8_t type, const std::vector<uint8_t>& fields);
int OnlineAnswer(std::vector<uint8_t>& answer, std::string& why);
bool OnlineHost(const std::string& server, const std::string& rules, bool priv = false);
uint32_t OnlineBuild();
bool OnlineJoin(const std::string& server, const std::string& invite, const std::string& code);
int OnlineState(std::string& name, int& players, std::string& code, std::string& why);
void OnlineStop();
}  // namespace net
namespace crypto {
void Random(void* out, size_t n);
}
namespace {
enum class Pop { None, Choice, More, Quit, Lan, WaitHost, WaitJoin, Servers, EnterAddr, Contacting, Online, EnterCode, Message,
                 EnterEmail, EnterNick, EnterFn, Asking, LostCode, Fights,
                 JoinOrAdmin, Admin, Players, PlayerAct, EnterServerName, EnterWelcome, ServerSet,
                 EnterPw, EnterOtp, NewPw, NewPw2, MoveOver, OfferPw, Forgot, EnterGuest, Page, EnterPage, PageAsk, UpdateAsk, LeaveAsk, DiscardAsk, Private };
// the account request out (Pop::Asking), and the server's answers (fn2_accounts.py)
enum class Ask { None, Check, Register, NewCode, SignIn, Resume, List, Players, Act, SetServer, SignInPw, MailCode, SetPw, Guest, Page,
                 CheckOtp };
enum : uint8_t { kOk = 0, kBadEmail = 10, kNickTaken, kNickBad, kRegisterSoon, kEmailSoon, kBadCode, kBanned,
                 kSignInAgain, kNotSignedIn, kMailFailed, kEmailTaken, kNoAccount, kLocked, kNotAllowed, kBadPassword,
                 kNeedUpdate, kPasswordWeak, kRegisterClosed };
// the server's INFO3_R flags (fn2_server.py): how its players sign in, as its owner chose
enum : int { kf2More = 1, kf2Tracks = 2, kf2Random = 4 };
enum : int { kfEmails = 2, kfPasswords = 4, kfPasswordsOnly = 8, kfGuests = 16, kfClosed = 32, kfPages = 64, kfRollback = 128 };
Pop g_up = Pop::None;      // the popup showing
Pop g_next = Pop::None;    // what a button chose to show next
std::atomic<bool> g_back_sfx{false};  // B took a menu back: the game's back sound ("cancel") at the next tick
// our entries (an address, an email, a code, a password, the server's texts) are typed on the game's own on-screen
// keyboard (cafeLib/stdVirKB, as Create Champ's names): loaded into _root.virKB at the first one, as the game's screens
// load it, and shown with the entry's prompt; DONE gives the entry's OK, its cancel the entry's CANCEL
enum class Kb { Off, Want, Loading, Shown };
std::atomic<Kb> g_kb{Kb::Off};
std::atomic<bool> g_kb_closed{false};  // it closed (FN2_VKBCLOSE)
int g_kb_wait = 0;                     // ticks spent loading it
std::string g_kb_text;                 // what it holds, read each tick while it is open
std::string g_kb_secret;               // a password's characters (the keyboard shows a star for each)
bool g_kb_failed = false;              // it never loaded: the entries' own popups instead
bool KbOn() { return !g_kb_failed && !std::getenv("FN2_NO_VKB"); }
bool g_chosen = false;     // a button (or B) came before this goPlayOnline; without one, the sixth row did
std::string g_address;     // this PC's addresses, while hosting
bool g_private = false;    // HOST A PRIVATE FIGHT: not in the join list, joined by its code
bool g_online = false;     // HOST chose online: the rules screen's START hosts on the server
struct Server { std::string address, name, invite, email, pass, key; };  // invite: protocol 2's, unused
std::vector<Server> g_servers;  // servers.txt
size_t g_server = 0;            // the one shown (g_servers.size(): "add a server")
std::string g_server_addr, g_server_name, g_server_invite;  // the one in use
std::string g_email, g_nick, g_pass, g_key;  // its account: email, nickname, login pass (hex), the server's key (hex)
int g_role = 0;                 // 2 owner, 1 admin
Ask g_ask = Ask::None;
Pop g_message_next = Pop::None; // where Pop::Message's OK goes
std::string g_fn_note;          // EnterFn's first words ("WELCOME BACK, ...")
bool g_has_pw = false;          // the account signing in has a password (the server's EMAIL_R)
bool g_again = false;           // signing in again: a new device or place
std::string g_otp;              // the emailed one-time code typed (empty: none, on a server that sends no email)
std::string g_pw1;              // the new password, typed once (NewPw), till it is typed again (NewPw2)
bool g_show_pw = false;         // Ctrl+R: the password's letters shown and read, not stars
bool g_offered = false;         // this run: the server's offer of a password already made
int g_server_flags = 0;         // the server's INFO3_R flags, kept from contacting it (each request starts afresh)
int ServerFlags() { return g_server_flags; }
struct Fight { std::string code, nick, rules; };
std::vector<Fight> g_fights;     // the server's join list, a page of it
size_t g_fight = 0;              // the one shown (g_fights.size(): the end of the page)
int g_fights_total = 0, g_fights_first = 0;
std::string g_joining;           // the host's nickname, while joining
std::string g_welcome;           // the server's welcome message (said once after signing in)
// the admin menu (owner and admins): a page of the server's players, the one shown, its actions
struct Player { uint32_t id; int role, flags; std::string nick; };
std::vector<Player> g_players;
size_t g_player = 0;
int g_players_total = 0, g_players_first = 0;
int g_act = 0;                   // the action shown (PlayerActions)
std::string g_new_name, g_new_welcome;  // what the owner sent (SET_SERVER; empty: unchanged)
uint8_t g_new_rollback = 0;              // and rollback: 0 unchanged, 1 off, 2 on
uint8_t g_new_classic = 0;               // and classic loading: 0 unchanged, 1 off, 2/3/4 10/20/30 s
int g_server_flags2 = 1;                 // INFO3_R's second flags (kf2More, kf2Tracks)
int g_server_classic = 0;                // the server's classic loading seconds (INFO3_R), 0 the players' own
std::string g_server_welcome;   // the server's welcome message, as it was at sign-in or last set
// the online menus' back stack: the menu screens shown on the way here (B and BACK go to the one before)
std::vector<Pop> g_trail;
size_t g_keep_player = SIZE_MAX, g_keep_fight = SIZE_MAX;  // back to a list: the item it was on
// real menus (kTitleMenus): screens shown as rows of the title menu instead of the popup
enum class Act {
    Online, Lan, LanHost, LanJoin, Host, Join, Admin, Players, Server, Back, EditName, EditWelcome,
    UseServer, AddServer, MoreServers, Fight, MoreFights, Player, MorePlayers, PlayerDo, HostPrivate, JoinCode,
    More, PageRow, Rollback, Classic, Tracks, Order, Private, ExitLobby
};
// SERVER SETTINGS' switches, as create-a-champ's first screen: left and right change one (its leftright sound), and
// leaving the screen saves what changed in one request. -1: unchanged
int g_set_rollback = -1, g_set_classic = -1, g_set_tracks = -1, g_set_order = -1;
bool g_set_saving = false;    // that request is out (Ask::SetServer)
std::atomic<bool> g_host_x{false};  // X on the join list: host a fight (the pad hook; the tick takes it)
std::atomic<int> g_lr{0};     // left (-1) or right (+1) pressed on SERVER SETTINGS (the pad hook; the tick takes it)
bool g_quiet_present = false;  // the menu shown again for a switch's new value: only the value said
struct Row {
    std::string text;  // drawn (a tape holds about 20 letters)
    Act act;
    int arg = 0;       // the server, fight, player or action
    std::string say;   // read when highlighted, if not the text
};
// Server pages (protocol 3, PAGE 0x24 -> PAGE_R 0x25, fn2_server.py Pages): menus the server makes, so what a server
// offers can grow with no new game. A page: a title, what is said as it opens, and up to six rows, each a label, what is
// said when highlighted, a kind and an argument. Kinds this game knows (kPageKinds tells the server):
//   0 open the page named by the argument     1 type a line (the row's say is the prompt), sent to that page
//   2 copy the argument (said first)           3 back                4 a yes/no question (say), yes asks that page
//   5 update: close the game and open its launcher                   6 show the argument as a message
// a kind from a newer server that this game doesn't know shows the row's say as a message.
struct PageRow { std::string label, say, arg; uint8_t kind = 0; };
std::string g_page_id, g_page_title, g_page_say;
std::vector<PageRow> g_page_rows;
std::vector<std::string> g_page_trail;   // the pages opened, for B
size_t g_page_pick = 0;                  // the row whose entry or question is up
bool g_page_start = false;               // the page asked for at sign-in ("@start"): empty, on to the server's menu
constexpr uint32_t kPageKinds = 0x7F;    // kinds 0..6
std::string g_update_text;               // Pop::UpdateAsk's question
bool g_menu_shown = false;               // the title menu shows our rows
Pop g_present = Pop::None;               // to show at the next tick (a real menu, or a popup after one)
std::atomic<bool> g_netplay_open{false};  // goPlayOnline opens NETPLAY (from GAME MODES), not the quit question
std::atomic<bool> g_modes_a{false};       // A on GAME MODES: which row, asked at the next tick
std::atomic<int> g_press_b{0};            // pad polls left to hold B for the player (GAME MODES back to the title)
std::atomic<bool> g_from_modes{false};    // NETPLAY came from GAME MODES: its back goes there
// the server's lobby is a place: an online session's end (the fight over, or a side backing out) brings the player back
// to it, still signed in, as the title menu settles; EXIT LOBBY (asked first) is the way out to the title's own rows
std::atomic<bool> g_lobby_return{false};
bool g_exit_lobby = false;                // LeaveAsk came from EXIT LOBBY: yes goes to the title, not the server list
std::atomic<bool> g_pick{false};         // A on one of our rows: which one, asked at the next tick
std::vector<Row> g_menu_rows;
constexpr size_t kMenuMax = 6;           // the rows the title menu draws (its tapes)
size_t g_servers_view = 0, g_fights_view = 0, g_players_view = 0;  // the first item a list's page shows
std::map<Pop, int> g_menu_row;           // the row last on each menu: kept while that menu is shown again (a switch's
                                         // new value, a popup closed over it); a menu opened or gone back to starts
                                         // on its first row, as the game's own screens do (their init selects menuItem0)
std::string g_menu_title;
Pop g_last_real = Pop::None;             // the real menu shown last (a popup over it leaves it; the title's rows clear it)
std::atomic<bool> g_popup_b{false};  // B on a question popup (the popup takes none of its own once A opened it)
std::atomic<bool> g_swallow{false};  // the game's own B came after ours: its goPlayOnline is for nothing
std::chrono::steady_clock::time_point g_backed;  // when B last went back from the tick: the popup's own B after it is the same press
std::atomic<bool> g_back{false};  // B (or Escape) pressed on a menu screen: back (the popup itself ignores it)
std::atomic<bool> g_close{false};
std::atomic<bool> g_moved{false};
bool g_rows_hidden = false;        // a popup is over our menu, whose rows are hidden: the title's are put back after it  // the cursor moved on our menu: the row reached is said at the next tick  // a real menu's back to the title: its rows put back at the next tick
int g_server_players = 0;
std::string g_entry;            // the text being typed (an address or a code)
std::string g_message;          // Pop::Message's text
std::string g_code;             // our code while hosting, as last shown
std::mutex g_keys_lock;
std::deque<uint8_t> g_keys;     // the window's characters while an entry popup is up
std::atomic<bool> g_entry_up{false};
std::chrono::steady_clock::time_point g_typed{};  // the last change to the entry (the popup shown again after it)
bool g_dirty = false;
Pop g_reshow = Pop::None;       // show this popup again at the next title-menu frame

const char* kCodeLetters = "ABCDEFGHJKLMNPQRSTUVWXYZ";  // the server's (no I or O)
const char* kAddrChars = "0123456789.:";
const char* kFnChars = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";  // FN codes (no I, O, 0 or 1)
const char* kEmailChars = "abcdefghijklmnopqrstuvwxyz0123456789@._-+";
const char* kNickChars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 ._-";
const char* kTextChars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .,!?'&-:()";
const char* kPwChars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
const char* kDigits = "0123456789";
bool IsPw(Pop p) { return p == Pop::EnterPw || p == Pop::NewPw || p == Pop::NewPw2; }
const char* EntrySet() {
    switch (g_up) {
    case Pop::EnterCode: return kCodeLetters;
    case Pop::EnterFn: return kFnChars;
    case Pop::EnterEmail: return kEmailChars;
    case Pop::EnterNick:
    case Pop::EnterGuest: return kNickChars;
    case Pop::EnterPw:
    case Pop::NewPw:
    case Pop::NewPw2: return kPwChars;
    case Pop::EnterOtp: return kDigits;
    case Pop::EnterServerName:
    case Pop::EnterWelcome:
    case Pop::EnterPage: return kTextChars;
    default: return kAddrChars;
    }
}
size_t EntryMax() {
    switch (g_up) {
    case Pop::EnterCode: return 4;
    case Pop::EnterFn: return 8;
    case Pop::EnterEmail: return 80;
    case Pop::EnterNick:
    case Pop::EnterGuest: return 16;
    case Pop::EnterPw:
    case Pop::NewPw:
    case Pop::NewPw2: return 64;
    case Pop::EnterOtp: return 6;
    case Pop::EnterServerName: return 40;
    case Pop::EnterWelcome:
    case Pop::EnterPage: return 150;
    default: return 21;
    }
}
// a character as the screen reader says it
std::string SaidChar(char c) {
    switch (c) {
    case '.': return "dot";
    case ':': return "colon";
    case '@': return "at";
    case '_': return "underscore";
    case '-': return "dash";
    case '+': return "plus";
    case ' ': return "space";
    case ',': return "comma";
    case '!': return "exclamation";
    case '?': return "question";
    case '\'': return "apostrophe";
    case '&': return "and";
    case '(': return "open paren";
    case ')': return "close paren";
    default:
        return std::isupper((unsigned char)c) && (g_up == Pop::EnterNick || g_up == Pop::EnterServerName || g_up == Pop::EnterWelcome)
                   ? "capital " + std::string(1, c)
                   : std::string(1, c);
    }
}

std::filesystem::path ServersFile() { return app::ExeDir() / "servers.txt"; }
void LoadServers() {
    g_servers.clear();
    std::ifstream f(ServersFile());
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        Server s;
        size_t at = 0;
        for (std::string* field : {&s.address, &s.name, &s.invite, &s.email, &s.pass, &s.key}) {
            const size_t tab = line.find('\t', at);
            *field = line.substr(at, tab == std::string::npos ? std::string::npos : tab - at);
            if (tab == std::string::npos) break;
            at = tab + 1;
        }
        if (!s.address.empty()) g_servers.push_back(s);
    }
}
// the server in use as it now is (g_server_*, g_email, g_pass, g_key)
void SaveServer() {
    LoadServers();
    bool found = false;
    for (auto& s : g_servers)
        if (s.address == g_server_addr) s.name = g_server_name, s.email = g_email, s.pass = g_pass, s.key = g_key, found = true;
    if (!found) g_servers.push_back({g_server_addr, g_server_name, "", g_email, g_pass, g_key});
    std::ofstream f(ServersFile(), std::ios::trunc);
    f << "# Fight Night Round 2 online servers, one a line: address<TAB>name<TAB>(unused)<TAB>email<TAB>login pass<TAB>"
         "server key. Delete a line to forget a server; keep this file to yourself (the login pass signs you in).\n";
    for (const auto& s : g_servers)
        f << s.address << '\t' << s.name << '\t' << s.invite << '\t' << s.email << '\t' << s.pass << '\t' << s.key << '\n';
}
// this copy of the game's device ID (16 random bytes, made once, kept beside the game)
std::vector<uint8_t> DeviceId() {
    static std::vector<uint8_t> id;
    if (!id.empty()) return id;
    const auto path = app::ExeDir() / "device_id.txt";
    std::ifstream f(path);
    std::string hex;
    f >> hex;
    if (hex.size() == 32) {
        for (size_t k = 0; k < 32; k += 2) id.push_back(uint8_t(std::strtoul(hex.substr(k, 2).c_str(), nullptr, 16)));
        return id;
    }
    id.resize(16);
    crypto::Random(id.data(), 16);
    std::ofstream o(path, std::ios::trunc);
    char buf[3];
    for (uint8_t b : id) std::snprintf(buf, sizeof buf, "%02x", b), o << buf;
    o << '\n';
    return id;
}
std::vector<uint8_t> Unhex(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t k = 0; k + 1 < hex.size(); k += 2) out.push_back(uint8_t(std::strtoul(hex.substr(k, 2).c_str(), nullptr, 16)));
    return out;
}
std::string ToHex(const uint8_t* p, size_t n) {
    std::string s;
    char buf[3];
    for (size_t k = 0; k < n; k++) std::snprintf(buf, sizeof buf, "%02x", p[k]), s += buf;
    return s;
}
void PutStr(std::vector<uint8_t>& v, const std::string& s) {
    const size_t n = std::min<size_t>(s.size(), 100);
    v.push_back(uint8_t(n));
    v.insert(v.end(), s.begin(), s.begin() + n);
}
// an account request: shown as Pop::Asking until the server answers (LanPopupTick)
Pop StartAsk(Ask what, uint8_t type, const std::vector<uint8_t>& fields) {
    g_ask = what;
    return net::OnlineAsk(g_server_addr, type, fields) ? Pop::Asking : Pop::None;
}
Pop AskSignIn(const std::string& code) {
    std::vector<uint8_t> f;
    PutStr(f, g_email);
    PutStr(f, code);
    const auto dev = DeviceId();
    f.insert(f.end(), dev.begin(), dev.end());
    f.push_back(1);  // this game knows passwords
    return StartAsk(Ask::SignIn, 0x15, f);
}
Pop AskSignInPw(const std::string& password) {
    std::vector<uint8_t> f;
    PutStr(f, g_email);
    PutStr(f, password);
    const auto dev = DeviceId();
    f.insert(f.end(), dev.begin(), dev.end());
    return StartAsk(Ask::SignInPw, 0x1E, f);
}
// SERVER SETTINGS left with switches changed: one request with them all (name and welcome unchanged)
Pop SaveSwitches() {
    std::vector<uint8_t> f;
    PutStr(f, "");
    PutStr(f, "");
    f.push_back(g_set_rollback < 0 ? 0 : g_set_rollback ? 2 : 1);
    f.push_back(g_set_classic < 0 ? 0 : uint8_t(1 + g_set_classic / 10));
    f.push_back(g_set_tracks < 0 ? 0 : g_set_tracks ? 2 : 1);
    f.push_back(g_set_order < 0 ? 0 : g_set_order ? 2 : 1);
    g_new_name.clear(), g_new_welcome.clear(), g_new_rollback = 0, g_new_classic = 0;
    g_set_saving = true;
    return StartAsk(Ask::SetServer, 0x1D, f);
}
// the emailed code checked before a password is asked for: SET_PASSWORD with no password (a server before this
// answers PASSWORD_WEAK: the password is asked for, and the code checked with it, as before)
Pop AskCheckOtp() {
    std::vector<uint8_t> f;
    PutStr(f, g_email);
    PutStr(f, g_otp);
    PutStr(f, "");
    const auto dev = DeviceId();
    f.insert(f.end(), dev.begin(), dev.end());
    return StartAsk(Ask::CheckOtp, 0x22, f);
}
Pop AskSetPw(const std::string& password) {
    std::vector<uint8_t> f;
    PutStr(f, g_email);
    PutStr(f, g_otp);
    PutStr(f, password);
    const auto dev = DeviceId();
    f.insert(f.end(), dev.begin(), dev.end());
    return StartAsk(Ask::SetPw, 0x22, f);
}
Pop AskMailCode() {
    std::vector<uint8_t> f;
    PutStr(f, g_email);
    return StartAsk(Ask::MailCode, 0x1F, f);
}
// a password to set: first the code the server emails (one that sends none: straight to the password)
Pop StartPassword() {
    g_otp.clear(), g_pw1.clear(), g_entry.clear();
    return ServerFlags() & kfEmails ? AskMailCode() : Pop::NewPw;
}
Pop AskList(int first) {
    std::vector<uint8_t> f;
    const uint32_t build = net::OnlineBuild();
    LOGR("fn2: online: the join list from %d (build %u)", first, build);
    for (int k = 0; k < 4; k++) f.push_back(uint8_t(build >> (8 * k)));
    f.push_back(uint8_t(first));
    return StartAsk(Ask::List, 0x18, f);
}
Pop AskPlayers(int first) {
    std::vector<uint8_t> f = {uint8_t(first), uint8_t(first >> 8)};
    return StartAsk(Ask::Players, 0x1A, f);
}
// the launcher's package this game came from (play\package.stamp, the SDK launcher's), for the server to tell an
// older one; empty when the game was not installed by a launcher
std::string PackageStamp() {
    std::ifstream in(app::ExeDir() / "package.stamp", std::ios::binary);
    std::string s;
    std::getline(in, s);
    return s.size() > 100 ? s.substr(0, 100) : s;
}
// PAGE: the page named, what was typed or chosen for it, this game's netplay build, its package, the row kinds it knows
Pop AskPage(const std::string& id, const std::string& input = "") {
    std::vector<uint8_t> f;
    PutStr(f, id);
    PutStr(f, input);
    const uint32_t build = net::OnlineBuild();
    for (int k = 0; k < 4; k++) f.push_back(uint8_t(build >> (8 * k)));
    PutStr(f, PackageStamp());
    for (int k = 0; k < 4; k++) f.push_back(uint8_t(kPageKinds >> (8 * k)));
    LOGR("fn2: online: page \"%s\"%s", id.c_str(), input.empty() ? "" : " (with an answer)");
    g_page_id = id;
    return StartAsk(Ask::Page, 0x24, f);
}
// the game's launcher, two folders up (the SDK launcher keeps the game in <short>\play beside itself): started, and
// the game closes so it can update the game; false when there is no launcher there
bool StartLauncher() {
#ifdef _WIN32
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(app::ExeDir().parent_path().parent_path(), ec)) {
        const std::string name = e.path().filename().string();
        if (name.size() > 12 && name.compare(name.size() - 12, 12, "Launcher.exe") == 0) {
            const std::wstring cmd = L"\"" + e.path().wstring() + L"\"";
            STARTUPINFOW si{sizeof(si)};
            PROCESS_INFORMATION pi{};
            std::wstring line = cmd;
            if (!CreateProcessW(e.path().c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                e.path().parent_path().c_str(), &si, &pi))
                return false;
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            LOGR("fn2: update: started %s, the game closes", name.c_str());
            app::Quit();
            return true;
        }
    }
#endif
    return false;
}
// what the admin may do to the player shown: (action number, what the popup says); 0: back to the players
std::vector<std::pair<int, std::string>> PlayerActions() {
    std::vector<std::pair<int, std::string>> out;
    if (g_player >= g_players.size()) return out;
    const Player& p = g_players[g_player];
    out.push_back({p.flags & 1 ? 2 : 1, p.flags & 1 ? "UNBAN " + p.nick + "?" : "BAN " + p.nick + " FROM THE SERVER?"});
    out.push_back({6, "MAKE " + p.nick + " A NEW FN CODE AND SHOW IT HERE, COPIED, FOR YOU TO SEND THEM? THEIR OLD ONE STOPS WORKING."});
    if (ServerFlags() & 2) out.push_back({3, "EMAIL " + p.nick + " A NEW FN CODE? THEIR OLD ONE STOPS WORKING."});
    if (g_role == 2) out.push_back({p.role == 1 ? 5 : 4, p.role == 1 ? "MAKE " + p.nick + " A PLAYER AGAIN (NO LONGER AN ADMIN)?"
                                                                     : "MAKE " + p.nick + " AN ADMIN?"});
    out.push_back({0, "BACK TO THE LIST OF PLAYERS?"});
    return out;
}
const char* RoleName(int role) { return role == 2 ? "OWNER" : role == 1 ? "ADMIN" : "PLAYER"; }
std::string Spelled(const std::string& s);
// the FN code an admin had made for a player (in RESULT after status and wait): said, shown, and copied
std::string ShownCode(const std::string& nick, const std::vector<uint8_t>& a) {
    if (a.size() < 6 || a.size() < size_t(6 + a[5])) return "THE SERVER DID NOT SEND THE CODE.";
    const std::string code((const char*)a.data() + 6, a[5]);
    const bool copied = net::CopyText(code);
    return nick + "'S NEW FN CODE IS " + code + ", SPELLED " + Spelled(code) + ". " +
           (copied ? "IT'S COPIED: PASTE IT INTO A MESSAGE TO THEM." : "WRITE IT DOWN FOR THEM.") +
           " THEY SIGN IN WITH THEIR EMAIL AND THIS CODE.";
}
// the screens shown as real menus
bool IsReal(Pop p) {
    return p == Pop::Choice || p == Pop::Lan || p == Pop::Servers || p == Pop::Online || p == Pop::Admin ||
           p == Pop::Fights || p == Pop::Players || p == Pop::PlayerAct || p == Pop::ServerSet || p == Pop::Page ||
           p == Pop::Private;
}
bool IsMenu(Pop p) {
    return p == Pop::Choice || p == Pop::Lan || p == Pop::Servers || p == Pop::Online || p == Pop::JoinOrAdmin || p == Pop::Admin || p == Pop::Players ||
           p == Pop::PlayerAct || p == Pop::Fights || p == Pop::ServerSet || p == Pop::Page || p == Pop::Private;
}
// a popup shown: a menu screen joins the trail (one already on it: back to it, the rest dropped)
void Track(Pop p) {
    if (p == Pop::None) return g_trail.clear();
    if (!IsMenu(p)) return;
    const auto at = std::find(g_trail.begin(), g_trail.end(), p);
    if (at != g_trail.end()) g_trail.erase(at + 1, g_trail.end());
    else g_trail.push_back(p);
}
Pop AskPlayers(int first);
Pop AskList(int first);
Pop Say(const std::string& text, Pop next);
// back: the menu screen before this one (lists asked again, as they now are); none: the popup closes
Pop Back() {
    if (g_up == Pop::Page && g_page_trail.size() > 1) {  // the server's page before this one, asked again
        g_page_trail.pop_back();
        const std::string to = g_page_trail.back();
        g_page_trail.pop_back();  // put back when it is shown
        return AskPage(to);
    }
    if (g_up == Pop::Page) g_page_trail.clear();
    if (!g_trail.empty() && g_trail.back() == g_up) g_trail.pop_back();
    if (g_trail.empty()) return Pop::None;  // NETPLAY's back: the title's own rows
    const Pop to = g_trail.back();
    if (to == Pop::Players) return g_keep_player = g_player, AskPlayers(g_players_first);
    if (to == Pop::Fights) return g_keep_fight = g_fight, AskList(g_fights_first);
    return to;
}
std::string Upper(std::string s);
// a real menu's rows and title; what is said as it opens
// a SERVER SETTINGS switch's value as shown, what was changed on the screen first
bool SwitchRollback() { return g_set_rollback >= 0 ? g_set_rollback == 1 : (g_server_flags & kfRollback) != 0; }
int SwitchClassic() { return g_set_classic >= 0 ? g_set_classic : g_server_classic; }
bool SwitchTracks() { return g_set_tracks >= 0 ? g_set_tracks == 1 : (g_server_flags2 & kf2Tracks) != 0; }
bool SwitchOrder() { return g_set_order >= 0 ? g_set_order == 1 : (g_server_flags2 & kf2Random) != 0; }
std::string SwitchValue(Act a) {
    if (a == Act::Rollback) return SwitchRollback() ? "ON" : "OFF";
    if (a == Act::Tracks) return SwitchTracks() ? "ON" : "OFF";
    if (a == Act::Order) return SwitchOrder() ? "RANDOM" : "A TO Z";
    const int c = SwitchClassic();
    return c ? std::to_string(c) + " SECONDS" : std::string("PLAYERS' OWN");
}
bool IsSwitch(Act a) { return a == Act::Rollback || a == Act::Classic || a == Act::Tracks || a == Act::Order; }
// left (-1) or right (+1) on a switch: its next value (rollback and tracks flip; classic: players' own, 10, 20, 30)
void SwitchStep(Act a, int d) {
    if (a == Act::Rollback) g_set_rollback = SwitchRollback() ? 0 : 1;
    if (a == Act::Tracks) g_set_tracks = SwitchTracks() ? 0 : 1;
    if (a == Act::Order) g_set_order = SwitchOrder() ? 0 : 1;
    if (a == Act::Classic) g_set_classic = ((SwitchClassic() / 10) + (d < 0 ? 3 : 1)) % 4 * 10;
    if (g_set_rollback == ((g_server_flags & kfRollback) ? 1 : 0)) g_set_rollback = -1;  // back as saved
    if (g_set_tracks == ((g_server_flags2 & kf2Tracks) ? 1 : 0)) g_set_tracks = -1;
    if (g_set_order == ((g_server_flags2 & kf2Random) ? 1 : 0)) g_set_order = -1;
    if (g_set_classic == g_server_classic) g_set_classic = -1;
}
bool SwitchesChanged() { return g_set_rollback >= 0 || g_set_classic >= 0 || g_set_tracks >= 0 || g_set_order >= 0; }
std::string MenuRows(Pop p) {
    g_menu_rows.clear();
    std::string say;
    if (p == Pop::Choice) {
        g_menu_title = "NETPLAY";
        g_menu_rows = {{"ONLINE", Act::Online}, {"LAN PLAY", Act::Lan}};
    } else if (p == Pop::Private) {
        g_menu_title = "PRIVATE FIGHTS";
        g_menu_rows = {{"HOST PRIVATE", Act::HostPrivate, 0, "HOST A PRIVATE FIGHT, JOINED BY ITS CODE"},
                       {"JOIN BY CODE", Act::JoinCode, 0, "JOIN A PRIVATE FIGHT BY ITS CODE"}};
        say = "Left out of the list of fights: the other player types its four-letter code.";
    } else if (p == Pop::Lan) {
        g_menu_title = "LAN PLAY";
        g_menu_rows = {{"HOST A FIGHT", Act::LanHost}, {"JOIN A FIGHT", Act::LanJoin}};
        say = "Play on your network.";
    } else if (p == Pop::Online) {
        g_menu_title = Upper(g_server_name.empty() ? g_server_addr : g_server_name);
        // six rows at most (the menu's tapes): private fights share one row, and EXIT LOBBY is always the last
        // hosting is X on the join list (NevEd 2026-12-25: as other games have it, and the room kept for more rows)
        g_menu_rows = {{"FIGHTS", Act::Join, 0, "FIGHTS: JOIN ONE THAT IS WAITING, OR PRESS X TO HOST ONE"},
                       {"PRIVATE FIGHTS", Act::Private, 0, "PRIVATE FIGHTS: HOST ONE, OR JOIN ONE BY ITS CODE"}};
        if (g_role >= 1) g_menu_rows.push_back({"ADMIN", Act::Admin});
        if (ServerFlags() & kfPages && g_server_flags2 & kf2More)  // nothing more on the server: no row for it
            g_menu_rows.push_back({"MORE", Act::More, 0, "MORE FROM THIS SERVER"});
        g_menu_rows.push_back({"EXIT LOBBY", Act::ExitLobby, 0, "EXIT LOBBY, TO THE TITLE SCREEN"});
        if (std::getenv("FN2_MENU_ROWS"))  // testing: as many rows as the menu draws
            while (g_menu_rows.size() < size_t(std::atoi(std::getenv("FN2_MENU_ROWS"))))
                g_menu_rows.push_back({"ROW " + std::to_string(g_menu_rows.size() + 1), Act::Back});
        say = (g_nick.empty() ? std::string() : "Signed in as " + g_nick + (g_role == 2 ? ", owner" : g_role == 1 ? ", admin" : "") + ". ") +
              std::to_string(g_server_players) + (g_server_players == 1 ? " player" : " players") + " on it." +
              (g_welcome.empty() ? std::string() : " The server says: " + g_welcome);
        g_welcome.clear();
    } else if (p == Pop::Servers) {
        g_menu_title = "ONLINE";
        LoadServers();
        const size_t n = g_servers.size(), fit = n <= kMenuMax - 1 ? n : kMenuMax - 2;
        if (g_servers_view >= n) g_servers_view = 0;
        for (size_t i = g_servers_view; i < n && i < g_servers_view + fit; i++) {
            const Server& sv = g_servers[i];
            g_menu_rows.push_back({Upper(sv.name.empty() ? sv.address : sv.name), Act::UseServer, int(i),
                                   sv.name.empty() ? sv.address : Upper(sv.name) + ", at " + sv.address});
        }
        if (fit < n) g_menu_rows.push_back({"MORE SERVERS", Act::MoreServers});
        g_menu_rows.push_back({"ADD A SERVER", Act::AddServer, 0, "ADD A SERVER BY TYPING ITS ADDRESS"});
        say = n == 0 ? "No servers saved yet." : n == 1 ? "1 server saved." : std::to_string(n) + " servers saved.";
        if (fit < n) say += " Servers " + std::to_string(g_servers_view + 1) + " to " +
                            std::to_string(std::min(n, g_servers_view + fit)) + ".";
    } else if (p == Pop::Fights) {
        g_menu_title = "FIGHTS";
        const size_t n = g_fights.size(), fit = kMenuMax - 1;
        if (g_fights_view >= n) g_fights_view = 0;
        for (size_t i = g_fights_view; i < n && i < g_fights_view + fit; i++) {
            const Fight& f = g_fights[i];
            g_menu_rows.push_back({Upper(f.nick), Act::Fight, int(i),
                                   Upper(f.nick) + (f.rules.empty() ? std::string() : ": " + f.rules)});
        }
        const bool more = g_fights_view + fit < n || g_fights_first + int(n) < g_fights_total;
        g_menu_rows.push_back({more ? "MORE FIGHTS" : "LOOK AGAIN", Act::MoreFights});
        say = g_fights_total == 0   ? "No fights are waiting. Press X to host one, or look again in a moment."
              : g_fights_total == 1 ? "1 fight is waiting."
                                    : std::to_string(g_fights_total) + " fights are waiting.";
        if (n && (more || g_fights_view || g_fights_first))
            say += " Fights " + std::to_string(g_fights_first + g_fights_view + 1) + " to " +
                   std::to_string(g_fights_first + std::min(n, g_fights_view + fit)) + ".";
        if (g_fights_total) say += " X hosts your own.";
    } else if (p == Pop::Players) {
        g_menu_title = "PLAYERS";
        const size_t n = g_players.size(), fit = kMenuMax - 1;
        if (g_players_view >= n) g_players_view = 0;
        for (size_t i = g_players_view; i < n && i < g_players_view + fit; i++) {
            const Player& pl = g_players[i];
            std::string tag = pl.role == 2 ? "OWNER" : pl.role == 1 ? "ADMIN" : "";
            if (pl.flags & 1) tag += tag.empty() ? "BANNED" : ", BANNED";
            g_menu_rows.push_back({Upper(pl.nick), Act::Player, int(i), Upper(pl.nick) + (tag.empty() ? "" : ", " + tag)});
        }
        const bool more = g_players_view + fit < n || g_players_first + int(n) < g_players_total;
        g_menu_rows.push_back({more ? "MORE PLAYERS" : "FROM THE START", Act::MorePlayers});
        say = std::to_string(g_players_total) + (g_players_total == 1 ? " player." : " players.");
        if (n && (more || g_players_view || g_players_first))
            say += " Players " + std::to_string(g_players_first + g_players_view + 1) + " to " +
                   std::to_string(g_players_first + std::min(n, g_players_view + fit)) + ".";
    } else if (p == Pop::PlayerAct) {
        const auto acts = PlayerActions();
        if (g_player < g_players.size()) {
            const Player& pl = g_players[g_player];
            g_menu_title = Upper(pl.nick);
            say = std::string(pl.role == 2 ? "Owner" : pl.role == 1 ? "Admin" : "Player") + (pl.flags & 1 ? ", banned." : ".");
        }
        for (size_t i = 0; i < acts.size(); i++) {
            const int a = acts[i].first;
            if (a == 0) continue;
            const char* label = a == 1 ? "BAN" : a == 2 ? "UNBAN" : a == 6 ? "NEW CODE: SHOW IT" : a == 3 ? "NEW CODE: EMAIL IT"
                              : a == 4 ? "MAKE ADMIN" : "MAKE PLAYER";
            g_menu_rows.push_back({label, Act::PlayerDo, int(i), acts[i].second});
        }
        if (g_menu_rows.empty()) g_menu_rows.push_back({"BACK", Act::Back});  // nothing to do to this player
    } else if (p == Pop::ServerSet) {
        g_menu_title = "SERVER SETTINGS";
        g_menu_rows = {{"NAME", Act::EditName, 0, "NAME: " + g_server_name},
                       {"WELCOME MESSAGE", Act::EditWelcome, 0,
                        "WELCOME MESSAGE: " + (g_server_welcome.empty() ? std::string("NONE") : g_server_welcome)},
                       {"ROLLBACK: < " + SwitchValue(Act::Rollback) + " >", Act::Rollback, 0,
                        "ROLLBACK NETCODE, " + SwitchValue(Act::Rollback) + ". LEFT AND RIGHT CHANGE IT."},
                       {"CLASSIC LOADING: < " + SwitchValue(Act::Classic) + " >", Act::Classic, 0,
                        "CLASSIC LOADING SCREENS, " + SwitchValue(Act::Classic) + ". LEFT AND RIGHT CHANGE IT."},
                       {"SERVER TRACKS: < " + SwitchValue(Act::Tracks) + " >", Act::Tracks, 0,
                        "THE SERVER'S OWN SONGS FOR ITS PLAYERS, " + SwitchValue(Act::Tracks) + ". LEFT AND RIGHT CHANGE IT."},
                       {"SONG ORDER: < " + SwitchValue(Act::Order) + " >", Act::Order, 0,
                        "THE ORDER OF THE SERVER'S SONGS, " + SwitchValue(Act::Order) + ". LEFT AND RIGHT CHANGE IT."}};
    } else if (p == Pop::Page) {
        g_menu_title = Upper(g_page_title.empty() ? std::string("MORE") : g_page_title);
        for (size_t i = 0; i < g_page_rows.size() && i < kMenuMax; i++)
            g_menu_rows.push_back({Upper(g_page_rows[i].label), Act::PageRow, int(i), g_page_rows[i].say.empty() ? std::string() : Upper(g_page_rows[i].say)});
        if (g_menu_rows.empty()) g_menu_rows.push_back({"BACK", Act::Back});
        say = g_page_say;
    } else if (p == Pop::Admin) {
        g_menu_title = "ADMIN";
        g_menu_rows = {{"PLAYERS", Act::Players}};
        if (g_role == 2) g_menu_rows.push_back({"SERVER SETTINGS", Act::Server});
    }
    return say;
}
Pop AskList(int first);
// A on a real menu's row
Pop MenuPick(int row) {
    if (row < 0 || row >= int(g_menu_rows.size())) return g_up;
    const Row& r = g_menu_rows[size_t(row)];
    switch (r.act) {
    case Act::Online: return Pop::Servers;
    case Act::Lan: return Pop::Lan;
    case Act::LanHost:
        g_online = g_private = false;
        LanRulesHost();  // the rules screen: hosting starts there and the host waits on it
        return Pop::None;
    case Act::LanJoin: g_online = false; return net::LanJoin() ? Pop::WaitJoin : Pop::None;
    case Act::Host:
    case Act::HostPrivate:
        net::OnlineStop();
        g_online = true;
        g_private = r.act == Act::HostPrivate;
        LanRulesHost();  // the rules screen: hosting on the server starts there and the host waits on it
        return Pop::None;
    case Act::Join: net::OnlineStop(); return AskList(0);
    case Act::JoinCode: net::OnlineStop(); g_entry.clear(); return Pop::EnterCode;
    case Act::Admin: return Pop::Admin;
    case Act::Private: return Pop::Private;
    case Act::ExitLobby: g_exit_lobby = true; return Pop::LeaveAsk;
    case Act::Players: return AskPlayers(0);
    case Act::Server: return Pop::ServerSet;
    case Act::EditName: g_entry = g_server_name; return Pop::EnterServerName;
    case Act::EditWelcome: g_entry = g_server_welcome; return Pop::EnterWelcome;
    case Act::Tracks:
    case Act::Order:
        return Pop::ServerSet;  // A on a switch: the tick steps it (as right)
    case Act::Rollback: {  // the owner's switch: fights paired from now on use rollback netcode, or not
        g_new_name.clear(), g_new_welcome.clear();
        g_new_classic = 0;
        g_new_rollback = g_server_flags & kfRollback ? 1 : 2;
        std::vector<uint8_t> f;
        PutStr(f, "");
        PutStr(f, "");
        f.push_back(g_new_rollback);
        return StartAsk(Ask::SetServer, 0x1D, f);
    }
    case Act::Classic: {  // the owner's hold of the loading screen before fights: players' own, 10, 20, 30 s, round
        g_new_name.clear(), g_new_welcome.clear();
        g_new_rollback = 0;
        g_new_classic = g_server_classic >= 30 ? 1 : g_server_classic >= 20 ? 4 : g_server_classic >= 10 ? 3 : 2;
        std::vector<uint8_t> f;
        PutStr(f, "");
        PutStr(f, "");
        f.push_back(0);  // rollback unchanged
        f.push_back(g_new_classic);
        return StartAsk(Ask::SetServer, 0x1D, f);
    }
    case Act::UseServer: {
        if (size_t(r.arg) >= g_servers.size()) return Pop::Servers;
        const Server& sv = g_servers[size_t(r.arg)];
        g_server = size_t(r.arg);
        g_server_addr = sv.address, g_server_name = sv.name, g_email = sv.email, g_pass = sv.pass, g_key = sv.key;
        return net::OnlineInfo(g_server_addr, g_key) ? Pop::Contacting : Pop::None;
    }
    case Act::AddServer: g_entry.clear(); return Pop::EnterAddr;
    case Act::MoreServers: g_servers_view += kMenuMax - 2, g_menu_row[g_up] = 0; return Pop::Servers;
    case Act::Fight: {
        if (size_t(r.arg) >= g_fights.size()) return Pop::Fights;
        g_fight = size_t(r.arg);
        g_entry = g_fights[g_fight].code;
        g_joining = g_fights[g_fight].nick;
        g_online = true;
        return net::OnlineJoin(g_server_addr, "", g_entry) ? Pop::WaitJoin : Pop::None;
    }
    case Act::MoreFights: {
        g_menu_row[g_up] = 0;
        if (g_fights_view + (kMenuMax - 1) < g_fights.size()) return g_fights_view += kMenuMax - 1, Pop::Fights;
        const int next = g_fights_first + int(g_fights.size());
        g_fights_view = 0;
        return AskList(next < g_fights_total ? next : 0);
    }
    case Act::Player: g_player = size_t(r.arg), g_act = 0; return Pop::PlayerAct;
    case Act::MorePlayers: {
        g_menu_row[g_up] = 0;
        if (g_players_view + (kMenuMax - 1) < g_players.size()) return g_players_view += kMenuMax - 1, Pop::Players;
        const int next = g_players_first + int(g_players.size());
        g_players_view = 0;
        return AskPlayers(next < g_players_total ? next : 0);
    }
    case Act::PlayerDo: {
        const auto acts = PlayerActions();
        if (g_player >= g_players.size() || size_t(r.arg) >= acts.size()) return Pop::Players;
        g_act = r.arg;
        std::vector<uint8_t> f;
        const uint32_t id = g_players[g_player].id;
        for (int k = 0; k < 4; k++) f.push_back(uint8_t(id >> (8 * k)));
        f.push_back(uint8_t(acts[size_t(r.arg)].first));
        PutStr(f, "");
        return StartAsk(Ask::Act, 0x1C, f);
    }
    case Act::More: g_page_trail.clear(); return AskPage("");
    case Act::PageRow: {
        if (size_t(r.arg) >= g_page_rows.size()) return Pop::Page;
        const PageRow& pr = g_page_rows[size_t(r.arg)];
        g_page_pick = size_t(r.arg);
        switch (pr.kind) {
        case 0: return AskPage(pr.arg);
        case 1: g_entry.clear(); return Pop::EnterPage;
        case 2: {
            const bool copied = net::CopyText(pr.arg);
            return Say(Upper(pr.say.empty() ? pr.arg : pr.say) + (copied ? ". IT'S COPIED." : "."), Pop::Page);
        }
        case 3: return Back();
        case 4: return Pop::PageAsk;
        case 5:
            if (StartLauncher()) return Pop::None;
            return Say("OPEN THE GAME'S LAUNCHER TO UPDATE IT: IT GETS THE NEW VERSION.", Pop::Page);
        case 6: return Say(pr.arg, Pop::Page);
        default: return Say(pr.say.empty() ? pr.label : pr.say, Pop::Page);  // from a newer server
        }
    }
    case Act::Back: break;
    }
    if (g_up == Pop::Online) net::OnlineStop();
    return Back();
}
// ActionScript by name: fn in the object at path, string arguments (up to 4); its result as text
std::string AskAS(X86Context& ctx, const char* fn, const char* path, std::initializer_list<const char*> args) {
    static uint32_t buf = 0;
    constexpr uint32_t kSlot = 1024, kOut = 6 * kSlot, kOutSize = 256;
    if (!buf) buf = mem::AllocSystem(kOut + kOutSize);
    char* host = static_cast<char*>(kernel::HostPtr(buf));
    auto put = [&](int slot, const char* s) {
        std::snprintf(host + slot * kSlot, kSlot, "%s", s);
        return buf + uint32_t(slot) * kSlot;
    };
    std::memset(host + kOut, 0, kOutSize);
    uint32_t a[8] = {put(0, fn), buf + kOut, put(1, path), uint32_t(args.size())};
    int n = 4;
    for (const char* s : args) {
        if (n - 4 >= 4) break;
        a[n] = put(n - 2, s);
        n++;
    }
    kernel::CallGuest(ctx, 0x19EDF0, a, size_t(n));
    host[kOut + kOutSize - 1] = 0;
    return std::string(host + kOut);
}
// show p: a real menu in the title menu, else (the title's own rows back first) the popup, or nothing
void Present(X86Context& ctx, Pop p) {
    if (IsReal(p)) {
        const bool again = std::find(g_trail.begin(), g_trail.end(), p) != g_trail.end();  // back to it, or a new page
        std::string say = MenuRows(p);
        if (again && p == Pop::Online) say.clear();  // signed in: said once
        const size_t row = again && p == g_last_real && size_t(g_menu_row[p]) < g_menu_rows.size() ? size_t(g_menu_row[p]) : 0;
        g_last_real = p;
        g_up = p;
        Track(p);
        g_entry_up = false;
        g_menu_shown = true;
        g_rows_hidden = false;
        const std::string first = g_menu_rows[row].say.empty() ? g_menu_rows[row].text : g_menu_rows[row].say;
        MenuOwnShown(first.c_str());
        AskAS(ctx, "callGF2", "_root.gMainScreen", {std::to_string(g_menu_rows.size()).c_str(), std::to_string(row).c_str()});
        if (!g_quiet_present) Speak((g_menu_title + ". " + (say.empty() ? std::string() : say + " ") + first).c_str());
        return;
    }
    if (p == Pop::None) {  // the title's own rows back
        if (g_menu_shown || g_rows_hidden) {
            AskAS(ctx, "callGF2", "_root.gMainScreen", {"9", "0"});  // every row enabled again (ours disable the rest)
            AskAS(ctx, "initGUI", "_root.gMainScreen", {});
        }
        g_menu_shown = g_rows_hidden = false;
        g_last_real = Pop::None;
    } else if (g_menu_shown) {  // a popup over our menu: its rows hidden, not the title's put back (read with the popup)
        g_menu_shown = false;
        g_rows_hidden = true;
        g_menu_rows.clear();
        MenuOwnShown("");
        AskAS(ctx, "callGF2", "_root.gMainScreen", {"0", "0"});
    }
    if (p == Pop::None) {
        g_up = Pop::None;
        g_chosen = false;  // a row's A (LanButton) left it set: the next goPlayOnline is QUIT GAME's
        Track(p);
        if (g_from_modes.exchange(false)) AskAS(ctx, "goGameModes", "_root.gMainScreen", {});  // NETPLAY's back: GAME MODES
        return;
    }
    g_chosen = true;
    g_next = p;
    AskAS(ctx, "goPlayOnline", "_root.gMainScreen", {});
}
Pop AskResume() {
    std::vector<uint8_t> f = Unhex(g_pass);
    const auto dev = DeviceId();
    f.insert(f.end(), dev.begin(), dev.end());
    f.push_back(1);  // this game knows passwords
    return StartAsk(Ask::Resume, 0x17, f);
}
Pop Say(const std::string& text, Pop next) {
    g_message = text;
    g_message_next = next;
    return Pop::Message;
}
std::string Wait(uint32_t seconds) {
    if (seconds >= 3600) return std::to_string((seconds + 1800) / 3600) + " HOURS";
    return std::to_string((seconds + 59) / 60) + " MINUTES";
}
// a WELCOME (signed in, or not): what to show next
Pop Welcomed(const std::vector<uint8_t>& a, Ask was) {
    const uint8_t st = a.empty() ? 255 : a[0];
    const auto str_at = [&](size_t at) {
        return at < a.size() ? std::string((const char*)a.data() + at + 1, std::min<size_t>(a[at], a.size() - at - 1)) : std::string();
    };
    if (st == kOk) {
        if (was != Ask::Resume && was != Ask::Guest && a.size() >= 17) g_pass = ToHex(a.data() + 1, 16);
        g_role = a.size() >= 18 ? a[17] : 0;
        g_nick = str_at(18);
        g_welcome = a.size() > 18 ? str_at(19 + a[18]) : std::string();
        g_server_welcome = g_welcome;
        SaveServer();
        const size_t wl = 19u + (a.size() > 18 ? a[18] : 0);
        const uint8_t flag = wl < a.size() && wl + 1 + a[wl] < a.size() ? a[wl + 1 + a[wl]] : 0;
        if (flag == 1) return Pop::MoveOver;  // passwords required: this account moves over first
        if (flag == 2 && !g_offered) return g_offered = true, Pop::OfferPw;
        ServerTracksSignedIn((g_server_flags2 & kf2Random) != 0);  // signed in: the server's songs play from now
        Speak(((was == Ask::Resume ? "Welcome back, " : was == Ask::SetPw ? "Password saved. Welcome, " : "Signed in. Welcome, ") +
               g_nick + ".").c_str());
        if (ServerFlags() & kfPages) {  // what the server has to say first (news, an update), else its menu
            g_page_start = true;
            g_page_trail.clear();
            return AskPage("@start");
        }
        return Pop::Online;
    }
    if (st == kSignInAgain || st == kNotSignedIn) {
        g_pass.clear();
        SaveServer();
        g_entry.clear();
        if (g_email.empty()) return Pop::EnterEmail;
        g_again = true;  // password or FN code: the server says which this account has
        std::vector<uint8_t> f;
        PutStr(f, g_email);
        return StartAsk(Ask::Check, 0x10, f);
    }
    if (st == kBadCode) {
        g_entry.clear();
        g_fn_note = "";
        return Say("THAT FN CODE IS NOT RIGHT. CHECK THE EMAIL AND TRY AGAIN.", Pop::EnterFn);
    }
    if (st == kLocked) return Say("TOO MANY WRONG TRIES: THIS ACCOUNT IS LOCKED FOR 15 MINUTES.", Pop::None);
    if (st == kNeedUpdate) {
        g_update_text = "THIS SERVER NEEDS A NEWER VERSION OF THE GAME. UPDATE NOW? THE GAME CLOSES AND ITS LAUNCHER "
                        "GETS THE NEW VERSION; YOUR SAVES ARE KEPT.";
        return Pop::UpdateAsk;
    }
    if (st == kNoAccount) {
        g_entry = g_email;
        return Say("THE SERVER DOES NOT KNOW THAT EMAIL ANY MORE. REGISTER AGAIN.", Pop::EnterEmail);
    }
    return Say("THE SERVER DID NOT ACCEPT THE SIGN-IN.", Pop::None);
}
// the server answered g_ask: what to show next
Pop Answered(const std::vector<uint8_t>& a) {
    const uint8_t st = a.empty() ? 255 : a[0];
    const Ask was = g_ask;
    g_ask = Ask::None;
    const auto str_at = [&](size_t at) {
        return at < a.size() ? std::string((const char*)a.data() + at + 1, std::min<size_t>(a[at], a.size() - at - 1)) : std::string();
    };
    const uint32_t wait = a.size() >= 5 ? a[1] | a[2] << 8 | a[3] << 16 | uint32_t(a[4]) << 24 : 0;
    if (st == kBanned) return Say("THIS ACCOUNT IS BANNED FROM THIS SERVER.", Pop::None);
    switch (was) {
    case Ask::Check:
        if (st == kOk) {
            g_nick = str_at(1);
            g_has_pw = a.size() > 2u + a[1] && a[2 + a[1]] & 1;
            g_fn_note = g_again ? "THIS LOOKS LIKE A NEW DEVICE OR A NEW PLACE: SIGN IN AGAIN. " : "WELCOME BACK, " + g_nick + ". ";
            if (!g_again) Speak(("Welcome back, " + g_nick + ".").c_str());
            g_again = false;
            g_entry.clear();
            if (g_has_pw && ServerFlags() & kfPasswords) return Pop::EnterPw;
            // a server that wants passwords and an account without one yet (moving over from FN codes): a code by
            // email, then a password, never an FN code
            if (ServerFlags() & kfPasswordsOnly) return StartPassword();
            return Pop::EnterFn;
        }
        g_again = false;
        if (st == kNoAccount && ServerFlags() & kfClosed)
            return Say("THIS SERVER ISN'T TAKING NEW PLAYERS. ASK ITS OWNER FOR AN ACCOUNT.", Pop::EnterEmail);
        if (st == kNoAccount) {
            g_entry.clear();
            return Pop::EnterNick;
        }
        return Say("THAT IS NOT AN EMAIL ADDRESS THE SERVER TAKES. CHECK IT AND TRY AGAIN.", Pop::EnterEmail);
    case Ask::Register:
        if (st == kOk && ServerFlags() & kfPasswords) {  // no FN code: the emailed code, then a password
            g_otp.clear(), g_pw1.clear(), g_entry.clear();
            if (!(ServerFlags() & kfEmails)) return Say("WELCOME, " + g_nick + ". NOW CHOOSE A PASSWORD.", Pop::NewPw);
            return Say("WELCOME, " + g_nick + ". A SIX-DIGIT CODE IS ON ITS WAY TO " + g_email +
                       ". CHECK YOUR INBOX (AND THE SPAM FOLDER), THEN TYPE IT TO CHOOSE YOUR PASSWORD.", Pop::EnterOtp);
        }
        if (st == kRegisterClosed) return Say("THIS SERVER ISN'T TAKING NEW PLAYERS. ASK ITS OWNER FOR AN ACCOUNT.", Pop::None);
        if (st == kOk || st == kEmailTaken) {
            g_fn_note = st == kOk ? "WELCOME, " + g_nick + ". " : "";
            g_entry.clear();
            return Say(st != kOk ? "THAT EMAIL IS ALREADY REGISTERED. TYPE ITS FN CODE."
                       : ServerFlags() & 2
                           ? "YOUR FN CODE IS ON ITS WAY TO " + g_email + ". CHECK YOUR INBOX (AND THE SPAM FOLDER), "
                             "AND KEEP THAT EMAIL: YOU NEED THE CODE ON A NEW DEVICE."
                           : "YOU'RE REGISTERED. THIS SERVER DOESN'T EMAIL CODES YET, SO ASK ITS OWNER FOR YOUR FN CODE, "
                             "THEN TYPE IT HERE. KEEP IT: YOU NEED IT ON A NEW DEVICE.",
                       Pop::EnterFn);
        }
        if (st == kNickTaken) return Say("THE NICKNAME " + g_nick + " IS TAKEN. PICK ANOTHER.", Pop::EnterNick);
        if (st == kNickBad)
            return Say("THAT NICKNAME IS NOT ALLOWED. USE 3 TO 16 LETTERS, NUMBERS, SPACES, DOTS, DASHES OR UNDERSCORES.",
                       Pop::EnterNick);
        if (st == kRegisterSoon) return Say("ONE NEW ACCOUNT PER CONNECTION EVERY 5 HOURS. TRY AGAIN IN " + Wait(wait) + ".", Pop::None);
        if (st == kBadEmail) return Say("THAT IS NOT AN EMAIL ADDRESS THE SERVER TAKES.", Pop::EnterEmail);
        return Say("THE SERVER COULD NOT SEND THE EMAIL. TRY AGAIN LATER.", Pop::None);
    case Ask::MailCode:
        g_entry.clear();
        if (st == kOk) return Say("A SIX-DIGIT CODE IS ON ITS WAY TO " + g_email + ". IT WORKS FOR 30 MINUTES.", Pop::EnterOtp);
        if (st == kEmailSoon)
            return Say("A CODE WAS SENT A MOMENT AGO. CHECK YOUR INBOX, OR TRY AGAIN IN " + std::to_string(wait) + " SECONDS.",
                       Pop::EnterOtp);
        return Say("THE SERVER COULD NOT SEND THE EMAIL. TRY AGAIN LATER.", Pop::Servers);
    case Ask::CheckOtp:
        g_entry.clear();
        if (st == kBadCode)
            return Say("THAT CODE IS NOT RIGHT, OR IT HAS RUN OUT. CHECK THE EMAIL, OR LEAVE IT EMPTY FOR A NEW ONE.", Pop::EnterOtp);
        if (st == kOk || st == kPasswordWeak) return Say("THE CODE IS RIGHT. NOW CHOOSE A PASSWORD.", Pop::NewPw);
        return Say("THE SERVER DID NOT CHECK THE CODE. TRY AGAIN.", Pop::EnterOtp);
    case Ask::Guest:
        if (st == kNickTaken) return g_entry.clear(), Say("SOMEONE ON THE SERVER IS USING " + g_nick + ". PICK ANOTHER.", Pop::EnterGuest);
        if (st == kNickBad)
            return g_entry.clear(), Say("THAT NICKNAME IS NOT ALLOWED. USE 3 TO 16 LETTERS, NUMBERS, SPACES, DOTS, DASHES OR UNDERSCORES.",
                                        Pop::EnterGuest);
        [[fallthrough]];
    case Ask::SignInPw:
    case Ask::SetPw:
        if (st == kBadPassword) {
            g_entry.clear();
            return Say("THAT PASSWORD IS NOT RIGHT. FORGOT IT? LEAVE IT EMPTY AND PRESS OK.", Pop::EnterPw);
        }
        if (was == Ask::SetPw && st == kBadCode) {
            g_entry.clear();
            return Say(g_otp.empty() ? std::string("THE SERVER WANTS A CODE FROM YOUR EMAIL FIRST.")
                                     : "THAT CODE IS NOT RIGHT, OR IT HAS RUN OUT. CHECK THE EMAIL, OR LEAVE IT EMPTY FOR A NEW ONE.",
                       g_otp.empty() ? Pop::Servers : Pop::EnterOtp);
        }
        if (st == kPasswordWeak) return g_entry.clear(), Say("A PASSWORD HAS 8 TO 64 CHARACTERS.", Pop::NewPw);
        [[fallthrough]];
    case Ask::SignIn:
    case Ask::Resume:
        return Welcomed(a, was);
    case Ask::NewCode:
        g_entry.clear();
        if (st == kOk) return Say("A NEW FN CODE IS ON ITS WAY TO " + g_email + ". YOUR OLD ONE NO LONGER WORKS.", Pop::EnterFn);
        if (st == kEmailSoon) return Say("ONE CODE EMAIL EVERY 20 MINUTES. TRY AGAIN IN " + Wait(wait) + ".", Pop::EnterFn);
        return Say("THE SERVER COULD NOT SEND THE EMAIL. TRY AGAIN LATER.", Pop::EnterFn);
    case Ask::Players: {
        if (st != kOk || a.size() < 6) return Say("ONLY THE OWNER AND ADMINS CAN SEE THE PLAYERS.", Pop::Online);
        g_players.clear();
        g_players_total = a[1] | a[2] << 8, g_players_first = a[3] | a[4] << 8;
        size_t at = 6;
        for (int k = 0; k < a[5] && at + 7 <= a.size(); k++) {
            Player p;
            p.id = a[at] | a[at + 1] << 8 | a[at + 2] << 16 | uint32_t(a[at + 3]) << 24;
            p.role = a[at + 4], p.flags = a[at + 5];
            p.nick = str_at(at + 6);
            at += 7 + a[at + 6];
            g_players.push_back(p);
        }
        g_player = g_keep_player < g_players.size() ? g_keep_player : 0;
        g_players_view = g_keep_player < g_players.size() ? g_player - g_player % (kMenuMax - 2) : 0;
        g_keep_player = SIZE_MAX;
        return Pop::Players;
    }
    case Ask::Act: {
        std::string done_text = "DONE.";
        if (st == kOk && g_player < g_players.size()) {  // the list as it now is
            const auto acts = PlayerActions();
            const int done = acts.empty() ? 0 : acts[g_act % acts.size()].first;
            Player& p = g_players[g_player];
            done_text = done == 1   ? p.nick + " IS BANNED."
                        : done == 2 ? p.nick + " IS NO LONGER BANNED."
                        : done == 3 ? "A NEW FN CODE IS ON ITS WAY TO " + p.nick + "."
                        : done == 6 ? ShownCode(p.nick, a)
                        : done == 4 ? p.nick + " IS NOW AN ADMIN."
                                    : p.nick + " IS NOW A PLAYER.";
            if (done == 1) p.flags |= 1;
            if (done == 2) p.flags &= ~1;
            if (done == 4) p.role = 1;
            if (done == 5) p.role = 0;
        }
        g_act = 0;
        if (st == kOk) return Say(done_text, Pop::Players);
        if (st == kEmailSoon) return Say("ONE CODE EMAIL EVERY 20 MINUTES: TRY AGAIN IN " + Wait(wait) + ".", Pop::Players);
        if (st == kMailFailed) return Say("THE SERVER COULD NOT SEND THE EMAIL.", Pop::Players);
        return Say("YOU CAN'T DO THAT TO THIS PLAYER.", Pop::Players);
    }
    case Ask::SetServer:
        if (g_set_saving) {  // the switches, saved on leaving the screen
            g_set_saving = false;
            if (st != kOk) {
                g_set_rollback = g_set_classic = g_set_tracks = g_set_order = -1;
                return Say("ONLY THE OWNER CAN CHANGE THE SERVER'S SETTINGS. NOTHING WAS SAVED.", Pop::Admin);
            }
            if (g_set_rollback >= 0) g_server_flags = g_set_rollback ? g_server_flags | kfRollback : g_server_flags & ~kfRollback;
            if (g_set_classic >= 0) g_server_classic = g_set_classic;
            if (g_set_tracks >= 0) g_server_flags2 = g_set_tracks ? g_server_flags2 | kf2Tracks : g_server_flags2 & ~kf2Tracks;
            if (g_set_order >= 0) g_server_flags2 = g_set_order ? g_server_flags2 | kf2Random : g_server_flags2 & ~kf2Random;
            const bool tracks = g_set_tracks >= 0 || g_set_order >= 0;
            g_set_rollback = g_set_classic = g_set_tracks = g_set_order = -1;
            return Say(std::string("SETTINGS SAVED.") +
                           (tracks ? (g_server_flags2 & kf2Tracks
                                          ? " PLAYERS GET THE SERVER'S SONGS WHEN THEY CONNECT."
                                          : " PLAYERS HEAR THEIR OWN SONGS AGAIN WHEN THEY CONNECT.")
                                   : ""),
                       Pop::Admin);
        }
        if (st != kOk) return Say("ONLY THE OWNER CAN CHANGE THE SERVER'S SETTINGS.", Pop::ServerSet);
        if (g_new_rollback) {
            const bool on = g_new_rollback == 2;
            g_new_rollback = 0;
            g_server_flags = on ? g_server_flags | kfRollback : g_server_flags & ~kfRollback;
            return Say(on ? "SAVED. FIGHTS ON THIS SERVER USE ROLLBACK NETCODE FROM NOW ON."
                          : "SAVED. FIGHTS ON THIS SERVER USE THE CLASSIC NETCODE FROM NOW ON.", Pop::ServerSet);
        }
        if (g_new_classic) {
            g_server_classic = g_new_classic == 1 ? 0 : (g_new_classic - 1) * 10;
            g_new_classic = 0;
            return Say(g_server_classic ? "SAVED. LOADING SCREENS ON THIS SERVER STAY UP " +
                                              std::to_string(g_server_classic) + " SECONDS FROM NOW ON."
                                        : std::string("SAVED. EACH PLAYER'S OWN CLASSIC LOADING SETTING IS USED FROM NOW ON."),
                       Pop::ServerSet);
        }
        if (!g_new_name.empty()) g_server_name = g_new_name, SaveServer();
        if (!g_new_welcome.empty()) g_server_welcome = g_new_welcome == "-" ? std::string() : g_new_welcome;
        return Say(!g_new_name.empty() ? "SAVED. PLAYERS SEE THE NEW NAME FROM NOW ON."
                   : g_new_welcome == "-" ? "SAVED. THERE IS NO WELCOME MESSAGE NOW."
                                          : "SAVED. PLAYERS HEAR IT AFTER SIGNING IN FROM NOW ON.", Pop::ServerSet);
    case Ask::Page: {
        // status, then title, say (u16 lengths), rows u8, each: label, say (u16), kind u8, arg (u16)
        const bool start = g_page_start;
        g_page_start = false;
        size_t at = 1;
        const auto str16 = [&]() {
            if (at + 2 > a.size()) return at = a.size(), std::string();
            const size_t n = std::min<size_t>(a[at] | a[at + 1] << 8, a.size() - at - 2);
            std::string out((const char*)a.data() + at + 2, n);
            at += 2 + n;
            return out;
        };
        if (st != kOk) return start ? Pop::Online : Say(a.size() > 1 ? str16() : "THE SERVER HAS NOTHING THERE.", g_page_trail.empty() ? Pop::Online : Pop::Page);
        g_page_title = str16();
        g_page_say = str16();
        const int n = at < a.size() ? a[at++] : 0;
        g_page_rows.clear();
        for (int k = 0; k < n && at < a.size(); k++) {
            PageRow r;
            r.label = str16();
            r.say = str16();
            r.kind = at < a.size() ? a[at++] : 6;
            r.arg = str16();
            g_page_rows.push_back(r);
        }
        if (start && g_page_rows.empty()) {  // nothing first: the server's menu, with anything it said
            if (!g_page_say.empty()) g_welcome = g_welcome.empty() ? g_page_say : g_welcome + " " + g_page_say;
            return Pop::Online;
        }
        if (start) g_trail.push_back(Pop::Online);  // B from the start page: the server's menu
        if (g_page_trail.empty() || g_page_trail.back() != g_page_id) g_page_trail.push_back(g_page_id);
        g_menu_row[Pop::Page] = 0;
        return Pop::Page;
    }
    case Ask::List: {
        if (st != kOk || a.size() < 4) return Say("THE SERVER DID NOT SEND THE LIST OF FIGHTS.", Pop::Online);
        g_fights.clear();
        g_fights_total = a[1], g_fights_first = a[2];
        size_t at = 4;
        for (int k = 0; k < a[3] && at + 4 < a.size(); k++) {
            Fight f;
            f.code.assign((const char*)a.data() + at, 4);
            at += 4;
            f.nick = str_at(at);
            at += 1 + (at < a.size() ? a[at] : 0);
            f.rules = str_at(at);
            at += 1 + (at < a.size() ? a[at] : 0);
            g_fights.push_back(f);
        }
        g_fight = g_keep_fight < g_fights.size() ? g_keep_fight : 0;
        g_fights_view = g_keep_fight < g_fights.size() ? g_fight - g_fight % (kMenuMax - 2) : 0;
        g_keep_fight = SIZE_MAX;
        return Pop::Fights;
    }
    default:
        return Pop::None;
    }
}
std::string Upper(std::string s) {
    for (char& c : s) c = char(std::toupper((unsigned char)c));
    return s;
}
// a code or an address said a character at a time ("G R M S", "1 4 9 dot 2 8")
std::string Spelled(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (!out.empty()) out += ' ';
        out += c == '.' ? std::string("DOT") : c == ':' ? std::string("COLON") : std::string(1, c);
    }
    return out;
}
bool IsEntry(Pop p) {
    return p == Pop::EnterAddr || p == Pop::EnterCode || p == Pop::EnterFn || p == Pop::EnterEmail || p == Pop::EnterNick ||
           p == Pop::EnterServerName || p == Pop::EnterWelcome || IsPw(p) || p == Pop::EnterOtp || p == Pop::EnterGuest ||
           p == Pop::EnterPage;
}
bool Entering() { return IsEntry(g_up); }
void Typed(char c) {
    if (g_up == Pop::EnterCode || g_up == Pop::EnterFn) c = char(std::toupper((unsigned char)c));
    if (g_up == Pop::EnterEmail) c = char(std::tolower((unsigned char)c));
    if (!c || !std::strchr(EntrySet(), c) || g_entry.size() >= EntryMax()) return;
    g_entry += c;
    Speak(IsPw(g_up) && !g_show_pw ? "star" : SaidChar(c).c_str());
    g_dirty = true, g_typed = std::chrono::steady_clock::now();
}
// Ctrl+V: the clipboard's text typed in (what the box can't take left out: an FN code's dash, spaces around it)
void Paste() {
    const std::string text = net::PasteText();
    const size_t before = g_entry.size();
    for (char c : text) {
        if (g_up == Pop::EnterCode || g_up == Pop::EnterFn) c = char(std::toupper((unsigned char)c));
        if (g_up == Pop::EnterEmail) c = char(std::tolower((unsigned char)c));
        if (c && std::strchr(EntrySet(), c) && g_entry.size() < EntryMax()) g_entry += c;
    }
    if (g_entry.size() == before) {
        Speak(text.empty() ? "Nothing to paste." : "Nothing in the clipboard fits here.");
        return;
    }
    if (IsPw(g_up) && !g_show_pw) Speak(("Pasted. " + std::to_string(g_entry.size()) + " characters.").c_str());
    else Speak(("Pasted. " + (g_up == Pop::EnterFn || g_up == Pop::EnterCode ? Spelled(g_entry) : g_entry)).c_str());
    g_dirty = true, g_typed = std::chrono::steady_clock::now();
}
void Erase() {
    if (g_entry.empty()) return;
    const char c = g_entry.back();
    g_entry.pop_back();
    Speak(((IsPw(g_up) && !g_show_pw ? std::string("star") : SaidChar(c)) + " deleted").c_str());
    g_dirty = true, g_typed = std::chrono::steady_clock::now();
}
// up or down: the last character changed to the next or previous one (none yet: the first one)
void Cycle(int dir) {
    const char* set = EntrySet();
    const int n = int(std::strlen(set));
    if (g_entry.empty()) g_entry += set[dir > 0 ? 0 : n - 1];
    else {
        const char* at = std::strchr(set, g_entry.back());
        const int i = at ? int(at - set) : 0;
        g_entry.back() = set[(i + dir + n) % n];
    }
    Speak(SaidChar(g_entry.back()).c_str());  // picking with the d-pad: the character is read (it has to be)
    g_dirty = true, g_typed = std::chrono::steady_clock::now();
}
// Ctrl+R on a password: its letters shown and read, or stars again
void ShowPw() {
    if (!IsPw(g_up)) return;
    g_show_pw = !g_show_pw;
    Speak(g_show_pw ? ("Showing the password. " + Spelled(g_entry)).c_str() : "Hiding the password.");
    g_dirty = true, g_typed = std::chrono::steady_clock::now() - std::chrono::seconds(1);
}
}  // namespace
bool KbLoadingOwn() { return g_kb == Kb::Loading || g_kb == Kb::Want; }

// each poll of controller 1 (src/common/test_pad.cpp, through PcSettingsKey). While an entry popup is up the d-pad
// and the left stick type instead of moving the highlight (A is then always OK, B CANCEL), and with the keyboard in
// use its bindings are held off: the characters type (OnlineTypingMessage).
void LanPopupPad(input::Pad& pad) {
    static uint16_t was = 0;
    static bool b_held = false;
    static bool modes_a = false;
    if (g_press_b > 0) {
        g_press_b--;
        pad.buttons = 0;
        std::memset(pad.analog, 0, sizeof pad.analog);
        if (g_press_b > 2) pad.analog[1] = 255;  // held a few polls, then let go
        return;
    }
    const bool a_now = pad.analog[0] > 128;
    if (a_now && !modes_a && Screen() == "GAMEMODES") g_modes_a = true;
    modes_a = a_now;
    if (pad.analog[1] > 128 && !b_held && IsMenu(g_up)) g_back = true;
    if (pad.analog[1] > 128 && !b_held && g_up != Pop::None && !IsMenu(g_up) && !IsReal(g_up) && !g_entry_up &&
        g_kb == Kb::Off)
        g_popup_b = true;
    b_held = pad.analog[1] > 128;
    {  // X on the join list hosts a fight
        static bool x_held = false;
        const bool x_now = pad.analog[input::kX - input::kA] > 128;
        if (!g_entry_up && g_menu_shown && g_up == Pop::Fights && g_kb == Kb::Off) {
            if (x_now && !x_held) g_host_x = true;
            pad.analog[input::kX - input::kA] = 0;
        }
        x_held = x_now;
    }
    if (!g_entry_up && g_menu_shown && g_up == Pop::ServerSet && g_kb == Kb::Off) {  // its switches: left and right
        static int lr_was = 0;
        int lr = (pad.buttons & 4) || pad.lx < -16000 ? -1 : (pad.buttons & 8) || pad.lx > 16000 ? 1 : 0;
        if (lr && lr != lr_was) g_lr = lr;
        lr_was = lr;
        pad.buttons &= uint16_t(~0x0C);
        pad.lx = 0;
    }
    if (!g_entry_up) {
        was = pad.buttons;
        return;
    }
    if (input::UsingKeyboard()) {
        pad.buttons = 0;
        std::memset(pad.analog, 0, sizeof pad.analog);
        pad.lx = pad.ly = pad.rx = pad.ry = 0;
        was = 0;
        return;
    }
    uint16_t dirs = pad.buttons & 0x0F;
    if (pad.ly > 16000) dirs |= 1;
    if (pad.ly < -16000) dirs |= 2;
    if (pad.lx < -16000) dirs |= 4;
    if (pad.lx > 16000) dirs |= 8;
    const uint16_t edge = dirs & uint16_t(~was);
    was = dirs;
    // A is always OK and B CANCEL (the popup's highlight starts on its second button, and the d-pad types here)
    static bool a_was = false, b_was = false;
    const bool a = pad.analog[0] > 128, b = pad.analog[1] > 128;
    const bool a_edge = a && !a_was, b_edge = b && !b_was;
    a_was = a, b_was = b;
    pad.analog[0] = pad.analog[1] = 0;
    if (edge || a_edge || b_edge) {
        std::lock_guard<std::mutex> hold(g_keys_lock);
        if (a_edge) g_keys.push_back(13);
        if (b_edge) g_keys.push_back(27);
        if (edge & 1) g_keys.push_back(0x80);  // up: the next character
        if (edge & 2) g_keys.push_back(0x81);  // down
        if (edge & 4) g_keys.push_back(8);     // left: erase
        if (edge & 8) g_keys.push_back(0x82);  // right: a new character
    }
    pad.buttons &= uint16_t(~0x0F);
    pad.lx = pad.ly = 0;
}

// the window thread: characters while an entry popup is up (true: taken)
bool OnlineTypingMessage(uint32_t msg, uintptr_t wp, intptr_t lp) {
    if (msg != 0x102 || !g_entry_up || app::OverlayOpen()) return false;  // WM_CHAR
    if ((wp == 13 || wp == 27) && (lp & (1 << 30))) return true;  // held on: once only
    std::lock_guard<std::mutex> hold(g_keys_lock);
    if (g_keys.size() < 64 && wp < 0x80) g_keys.push_back(uint8_t(wp));
    return true;
}

// FN2_PAD_FILE's CHARS: (tests): typed as if on the keyboard
void OnlineTypeTest(const std::string& text) {
    if (g_kb == Kb::Shown) {  // on the game's keyboard
        for (char c : text) TypingInject(uint8_t(c));
        return;
    }
    std::lock_guard<std::mutex> hold(g_keys_lock);
    for (char c : text)
        if (g_keys.size() < 64) g_keys.push_back(uint8_t(c));
}

// 0: the first button (goOnline), 1: the second (goCareer), also B on the title menu with no popup up; 2: B on a
// menu screen (back)
extern std::atomic<int64_t> g_button_at;  // below
void LanButton(int button) {
    if (Screen() != "MAINMENU") return;
    if (g_kb == Kb::Shown) {  // the keyboard's own Enter or A also reached the popup under it: the keyboard's close
        LOGR("fn2: menus: button %d under the on-screen keyboard: its close answers", button);  // (KbTick) answers
        return;
    }
    LOGR("fn2: menus: button %d on %d (menu %d, back %d)", button, int(g_up), int(g_menu_shown), int(g_back.load()));
    g_button_at = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now().time_since_epoch()).count();
    if (button == 1 && std::chrono::steady_clock::now() - g_backed < std::chrono::milliseconds(600)) {
        g_swallow = true;
        return;
    }
    g_chosen = true;
    g_entry_up = false;
    if (g_menu_shown && IsReal(g_up)) {  // a real menu: A on a row (which one: the next tick), else back
        g_back = false;
        if (button == 0) g_pick = true, g_next = Pop::None;
        else if (g_up == Pop::ServerSet) g_next = Pop::DiscardAsk;  // B: asked first, as the game's settings screens do
        else if (g_up == Pop::Online) g_next = Pop::LeaveAsk;  // leaving the server: asked first
        else if (g_back_sfx = true, (g_next = Back()) == Pop::None) g_close = true;  // back to the title's own rows: at the next tick
        return;
    }
    if (button == 1 && IsMenu(g_up) && g_back.exchange(false)) button = 2;  // the popup took B as its second button
    if (button == 2) {  // B on a menu: back
        g_back_sfx = true;
        g_next = Back();
        if (g_next == Pop::None) net::OnlineStop();
        return;
    }
    switch (g_up) {
    case Pop::None: g_next = Pop::Quit; break;  // B
    case Pop::Choice: g_next = button == 0 ? Pop::Servers : Pop::More; break;
    case Pop::More: g_next = button == 0 ? Pop::Lan : Pop::Quit; break;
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
            g_online = false;
            LanRulesHost();  // the rules screen: hosting starts there and the host waits on it
        } else {
            g_online = false;
            g_next = net::LanJoin() ? Pop::WaitJoin : Pop::None;
        }
        break;
    case Pop::Servers:
        if (button == 0 && g_server < g_servers.size()) {
            const Server& s = g_servers[g_server];
            g_server_addr = s.address, g_server_name = s.name, g_email = s.email, g_pass = s.pass, g_key = s.key;
            g_next = net::OnlineInfo(g_server_addr, g_key) ? Pop::Contacting : Pop::None;
        } else if (button == 0) {
            g_entry.clear();
            g_next = Pop::EnterAddr;
        } else if (g_servers.empty()) {
            g_next = Pop::None;  // nothing to go on to: B leaves
        } else {
            g_server = (g_server + 1) % (g_servers.size() + 1);
            g_next = Pop::Servers;
        }
        break;
    case Pop::EnterAddr:
        if (button == 0 && !g_entry.empty()) {
            g_server_addr = g_entry;
            g_server_name.clear(), g_email.clear(), g_pass.clear(), g_key.clear();
            for (const auto& s : g_servers)  // one already saved: its account too
                if (s.address == g_entry) g_server_name = s.name, g_email = s.email, g_pass = s.pass, g_key = s.key;
            g_next = net::OnlineInfo(g_server_addr, g_key) ? Pop::Contacting : Pop::None;
        } else {
            g_next = button == 0 ? Pop::EnterAddr : Pop::Servers;
        }
        break;
    case Pop::Contacting:
        if (button == 0) {
            net::OnlineStop();
            g_next = Pop::Servers;
        } else {
            g_next = Pop::Contacting;
        }
        break;
    case Pop::EnterEmail:
        if (button == 0 && g_entry.find('@') != std::string::npos && g_entry.find('.') != std::string::npos) {
            g_email = g_entry;
            std::vector<uint8_t> f;
            PutStr(f, g_email);
            g_next = StartAsk(Ask::Check, 0x10, f);
        } else if (button == 0) {
            Speak("Type your email address.");
            g_next = Pop::EnterEmail;
        } else {
            g_next = Pop::Servers;
        }
        break;
    case Pop::EnterNick:
        if (button == 0 && g_entry.size() >= 3) {
            g_nick = g_entry;
            std::vector<uint8_t> f;
            PutStr(f, g_email);
            PutStr(f, g_nick);
            g_next = StartAsk(Ask::Register, 0x12, f);
        } else if (button == 0) {
            Speak("A nickname has 3 to 16 characters.");
            g_next = Pop::EnterNick;
        } else {
            g_entry = g_email;
            g_next = Pop::EnterEmail;
        }
        break;
    case Pop::EnterPw:
        if (button == 0 && !g_entry.empty()) g_next = AskSignInPw(g_entry);
        else if (button == 0) g_next = Pop::Forgot;
        else g_next = Pop::Servers;
        g_entry.clear();
        break;
    case Pop::Forgot:
        g_next = button == 0 && ServerFlags() & kfEmails ? StartPassword() : Pop::EnterPw;
        break;
    case Pop::EnterOtp:
        if (button == 0 && g_entry.size() == 6) {
            g_otp = g_entry, g_entry.clear();
            g_next = AskCheckOtp();  // the code right first, then the password
        } else if (button == 0 && g_entry.empty()) {
            g_next = AskMailCode();  // another code
        } else if (button == 0) {
            Speak("The code has six digits. Leave it empty for a new one.");
            g_next = Pop::EnterOtp;
        } else {
            g_next = Pop::Servers;
        }
        break;
    case Pop::NewPw:
        if (button == 0 && g_entry.size() >= 8) {
            g_pw1 = g_entry, g_entry.clear();
            g_next = Pop::NewPw2;
        } else if (button == 0) {
            Speak("A password has at least 8 characters.");
            g_next = Pop::NewPw;
        } else {
            g_pw1.clear(), g_entry.clear();
            g_next = Pop::Servers;
        }
        break;
    case Pop::NewPw2:
        if (button == 0 && g_entry == g_pw1) {
            g_next = AskSetPw(g_pw1);
            g_pw1.clear();
        } else if (button == 0) {
            g_pw1.clear();
            g_next = Say("THE TWO PASSWORDS DON'T MATCH. TYPE IT AGAIN.", Pop::NewPw);
        } else {
            g_pw1.clear();
            g_next = Pop::Servers;
        }
        g_entry.clear();
        break;
    case Pop::MoveOver:
    case Pop::OfferPw:
        if (button == 0) g_next = StartPassword();
        else if (g_up == Pop::OfferPw) g_next = Pop::Online;
        else {
            net::OnlineStop();
            g_next = Pop::Servers;
        }
        break;
    case Pop::EnterGuest:
        if (button == 0 && g_entry.size() >= 3) {
            g_nick = g_entry;
            std::vector<uint8_t> f;
            PutStr(f, g_nick);
            g_next = StartAsk(Ask::Guest, 0x23, f);
        } else if (button == 0) {
            Speak("A nickname has 3 to 16 characters.");
            g_next = Pop::EnterGuest;
        } else {
            g_next = Pop::Servers;
        }
        break;
    case Pop::EnterFn:
        if (button == 0 && g_entry.size() == 8) {
            g_next = AskSignIn(g_entry);
        } else if (button == 0 && g_entry.empty()) {
            g_next = Pop::LostCode;
        } else if (button == 0) {
            Speak("An FN code has eight letters and numbers. Leave it empty if you lost it.");
            g_next = Pop::EnterFn;
        } else {
            g_next = Pop::Servers;
        }
        break;
    case Pop::LostCode:
        if (button == 0 && ServerFlags() & kfPasswords && ServerFlags() & kfEmails) {
            g_next = StartPassword();  // a server with passwords: the emailed one-time code, then a new password
        } else if (button == 0 && ServerFlags() & 2) {
            std::vector<uint8_t> f;
            PutStr(f, g_email);
            g_next = StartAsk(Ask::NewCode, 0x14, f);
        } else {
            g_entry.clear();
            g_next = Pop::EnterFn;
        }
        break;
    case Pop::Asking:
        if (button == 0) {
            net::OnlineStop();
            g_ask = Ask::None;
            g_next = Pop::Servers;
        } else {
            g_next = Pop::Asking;
        }
        break;
    case Pop::Online:
        net::OnlineStop();
        if (button == 0) {
            g_next = Pop::None;
            g_online = true;
            LanRulesHost();  // the rules screen: hosting on the server starts there and the host waits on it
        } else if (g_role >= 1) {
            g_next = Pop::JoinOrAdmin;
        } else {
            g_next = AskList(0);  // the fights waiting, by their hosts' nicknames
        }
        break;
    case Pop::JoinOrAdmin:
        g_next = button == 0 ? AskList(0) : Pop::Admin;
        break;
    case Pop::Admin:
        if (button == 0) g_next = AskPlayers(0);
        else if (g_role == 2) {
            g_entry = g_server_name;
            g_next = Pop::EnterServerName;
        } else g_next = Back();
        break;
    case Pop::Players:
        if (button == 0 && g_player < g_players.size()) {
            g_act = 0;
            g_next = Pop::PlayerAct;
        } else if (button == 0) {  // more: the next page, or from the start
            const int next = g_players_first + int(g_players.size());
            g_next = AskPlayers(next < g_players_total ? next : 0);
        } else if (g_player >= g_players.size()) {
            g_next = Back();
        } else {
            g_player++;
            g_next = Pop::Players;
        }
        break;
    case Pop::PlayerAct: {
        const auto acts = PlayerActions();
        if (acts.empty()) {
            g_next = Pop::Players;
        } else if (button == 0 && acts[g_act % acts.size()].first == 0) {
            g_next = Back();  // the list, as it now is
        } else if (button == 0) {
            std::vector<uint8_t> f;
            const uint32_t id = g_players[g_player].id;
            for (int k = 0; k < 4; k++) f.push_back(uint8_t(id >> (8 * k)));
            f.push_back(uint8_t(acts[g_act % acts.size()].first));
            PutStr(f, "");
            g_next = StartAsk(Ask::Act, 0x1C, f);
        } else {
            g_act = (g_act + 1) % int(acts.size());
            g_next = Pop::PlayerAct;
        }
        break;
    }
    case Pop::EnterServerName:  // one setting at a time: the other sent empty (unchanged)
    case Pop::EnterWelcome:
        if (button == 0 && !(g_up == Pop::EnterServerName && (g_entry.empty() || g_entry == g_server_name)) &&
            !(g_up == Pop::EnterWelcome && g_entry == g_server_welcome)) {
            g_new_name = g_up == Pop::EnterServerName ? g_entry : std::string();
            g_new_welcome = g_up == Pop::EnterWelcome ? (g_entry.empty() ? std::string("-") : g_entry) : std::string();
            g_new_rollback = 0;
            g_new_classic = 0;
            std::vector<uint8_t> f;
            PutStr(f, g_new_name);
            PutStr(f, g_new_welcome);
            g_entry.clear();
            g_next = StartAsk(Ask::SetServer, 0x1D, f);
        } else {
            g_entry.clear();
            g_next = Pop::ServerSet;  // cancel, or nothing changed
        }
        break;
    case Pop::Fights:
        if (button == 0 && g_fight < g_fights.size()) {
            g_entry = g_fights[g_fight].code;
            g_joining = g_fights[g_fight].nick;
            g_next = net::OnlineJoin(g_server_addr, "", g_entry) ? Pop::WaitJoin : Pop::None;
            g_online = true;
        } else if (button == 0) {  // look again: the next page, or from the start
            const int next = g_fights_first + int(g_fights.size());
            g_next = AskList(next < g_fights_total ? next : 0);
        } else if (g_fights.empty() || g_fight >= g_fights.size()) {
            g_next = Back();
        } else {
            g_fight++;
            g_next = Pop::Fights;
        }
        break;
    case Pop::EnterCode:
        if (button == 0 && g_entry.size() == 4) {
            g_next = net::OnlineJoin(g_server_addr, g_server_invite, g_entry) ? Pop::WaitJoin : Pop::None;
            g_online = true;
        } else if (button == 0) {
            Speak("A code has four letters.");
            g_next = Pop::EnterCode;
        } else {
            g_next = Pop::Online;
        }
        break;
    case Pop::WaitHost:
    case Pop::WaitJoin:
        if (button == 0) {
            if (g_online) net::OnlineStop();
            else net::LanCancel();
            g_next = Pop::None;
            Speak(g_online ? "Online play cancelled." : "LAN play cancelled.");
        } else {
            g_next = g_up;  // keep waiting: shown again
        }
        break;
    case Pop::Message:
        g_next = g_message_next;
        g_message_next = Pop::None;
        break;
    case Pop::EnterPage:
        if (button == 0 && g_page_pick < g_page_rows.size()) {
            const std::string typed = g_entry;
            g_entry.clear();
            g_next = AskPage(g_page_rows[g_page_pick].arg, typed);
        } else {
            g_entry.clear();
            g_next = Pop::Page;
        }
        break;
    case Pop::PageAsk:
        g_next = button == 0 && g_page_pick < g_page_rows.size() ? AskPage(g_page_rows[g_page_pick].arg, "yes") : Pop::Page;
        break;
    case Pop::DiscardAsk:  // B on SERVER SETTINGS: yes drops what changed and goes back, no stays
        if (button == 0) {
            g_set_rollback = g_set_classic = g_set_tracks = g_set_order = -1;
            g_back_sfx = true;
            if (!g_trail.empty() && g_trail.back() == Pop::ServerSet) g_trail.pop_back();
            g_next = g_trail.empty() ? Pop::None : g_trail.back();
        } else {
            g_next = Pop::ServerSet;
        }
        break;
    case Pop::LeaveAsk:
        if (button == 0) {  // left: what the server gave is put back to the player's own, then the menu before it
            ServerTracksLeave();
            net::OnlineStop();
            if (!g_trail.empty() && g_trail.back() == Pop::Online) g_trail.pop_back();
            if (g_exit_lobby) g_trail.clear();  // EXIT LOBBY: the title's own rows
            g_next = g_trail.empty() ? Pop::None : g_trail.back();
            g_online = false;
            LOGR("fn2: menus: left the server%s", g_exit_lobby ? " (exit lobby)" : "");
        } else {
            g_next = Pop::Online;
        }
        g_exit_lobby = false;
        break;
    case Pop::UpdateAsk:
        if (button == 0 && StartLauncher()) g_next = Pop::None;
        else if (button == 0) g_next = Say("OPEN THE GAME'S LAUNCHER TO UPDATE IT: IT GETS THE NEW VERSION.", Pop::None);
        else g_next = Pop::None;
        break;
    }
    g_up = Pop::None;
}

// goPlayOnline: true shows the popup, its texts set here
// the keyboard's prompt for an entry (one line over the keys; a longer note is said first)
std::string KbInfo(Pop p) {
    switch (p) {
    case Pop::EnterAddr: return "THE SERVER'S ADDRESS, SUCH AS 1.2.3.4:41960";
    case Pop::EnterEmail: return "YOUR EMAIL ADDRESS";
    case Pop::EnterNick: return "NEW HERE? PICK A NICKNAME, 3 TO 16 CHARACTERS";
    case Pop::EnterGuest: return "PICK A NICKNAME, 3 TO 16 CHARACTERS";
    case Pop::EnterFn: return "YOUR FN CODE FROM THE SERVER'S EMAIL. LOST IT? LEAVE IT EMPTY";
    case Pop::EnterPw: return "YOUR PASSWORD. FORGOT IT? LEAVE IT EMPTY";
    case Pop::NewPw: return "CHOOSE A PASSWORD, 8 TO 64 CHARACTERS";
    case Pop::NewPw2: return "TYPE THE SAME PASSWORD AGAIN";
    case Pop::EnterOtp: return "THE SIX-DIGIT CODE EMAILED TO YOU. NONE? LEAVE IT EMPTY";
    case Pop::EnterServerName: return "THE SERVER'S NAME, AS PLAYERS SEE IT";
    case Pop::EnterWelcome: return "A WELCOME MESSAGE PLAYERS HEAR AFTER SIGNING IN";
    case Pop::EnterCode: return "THE FIGHT'S FOUR-LETTER CODE";
    case Pop::EnterPage: return g_page_pick < g_page_rows.size() ? Upper(g_page_rows[g_page_pick].say) : std::string();
    default: return "";
    }
}
// each title-menu tick: the keyboard loaded, shown for the entry up, and its answer taken when it closes (true: it
// is busy, nothing else this tick)
bool KbTick(X86Context& ctx) {
    const Kb kb = g_kb;
    if (kb == Kb::Off) return false;
    if (!IsEntry(g_up)) {  // left meanwhile (the session began, the screen changed)
        if (kb == Kb::Shown) AskAS(ctx, "close", "_root.virKB", {});
        g_kb = Kb::Off;
        TypingFree(false, false);
        return false;
    }
    if (kb == Kb::Want || kb == Kb::Loading) MenuDropPending();  // the reader quiet until it is set up (says itself)
    if (kb == Kb::Want) {  // a popup that just closed gone first (the reader would read its texts with the keyboard's)
        const bool popup = PopupShown(ctx);
        if ((++g_kb_wait < 12 || popup) && g_kb_wait < 150) return true;
    }
    if (kb == Kb::Want || kb == Kb::Loading) {
        if (AskAS(ctx, "isValid", "_root.virKB", {"abc"}) != "true") {  // not loaded (yet)
            if (kb == Kb::Want) {
                AskAS(ctx, "createEmptyMovieClip", "_root", {"virKB", "799"});
                AskAS(ctx, "loadMovie", "_root.virKB", {"cafeLib/stdVirKB.swf"});
                g_kb = Kb::Loading, g_kb_wait = 12;
                LOGR("fn2: menus: loading the on-screen keyboard");
            } else if (++g_kb_wait > 312) {  // never came: the entry's own popup instead
                LOGR("fn2: menus: the on-screen keyboard did not load");
                g_kb = Kb::Off;
                g_chosen = true, g_next = g_up, g_kb_failed = true;
                AskAS(ctx, "goPlayOnline", "_root.gMainScreen", {});
            }
            return true;
        }
        if (kb == Kb::Loading) {  // just loaded: its own first frame runs (it shows itself once) before it is set up
            g_kb = Kb::Want, g_kb_wait = -20;
            return true;
        }
        const Pop p = g_up;
        const bool pw = IsPw(p);
        TypingFree(true, pw && !g_show_pw);
        g_kb_closed = false;
        AskAS(ctx, "close", "_root.virKB", {});  // not initialised (loading it shows it once): init() sets it up
        AskAS(ctx, "init", "_root.virKB", {});   // its defaults, and the pad (the patch above)
        g_kb_text = pw ? "" : g_entry;
        g_kb_secret.clear();
        // init() leaves it with no shortest or longest (255, as numbers: strings from here compare as strings), every
        // key, and no check of its own: the entry's own checks answer, and its longest is kept here
        AskAS(ctx, "display", "_root.virKB", {"", pw ? "" : g_entry.c_str(), KbInfo(p).c_str()});
        // it may show its example in place of the value (cleared at the first key): back() clears that and ends it,
        // and the value goes in as typed
        if (!pw && !g_entry.empty() &&
            AskAS(ctx, "substr", "_root.virKB.txtOutput.text", {"0", "200"}) != g_entry + "_") {
            AskAS(ctx, "back", "_root.virKB", {});
            AskAS(ctx, "append", "_root.virKB", {g_entry.c_str()});
        }
        g_kb = Kb::Shown;
        MenuDropPending();  // the reader leaves its first draw alone (and the popup before it, never read): said here
        static bool told = false;  // how to use it, the first time
        std::string say = KbInfo(p) + ".";
        if (!pw && !g_entry.empty()) say += " It has " + g_entry + ".";
        if (!told) say += " Type it, or pick letters with the d-pad and A. START or Enter when done, B or Escape to cancel.";
        told = true;
        Speak(say.c_str());
        LOGR("fn2: menus: the on-screen keyboard for %d", int(p));
        return true;
    }
    if (!g_kb_closed.exchange(false)) {  // open: typing (what it holds kept: closing may change it)
        std::string text = AskAS(ctx, "substr", "_root.virKB.txtOutput.text", {"0", "200"});
        if (!text.empty() && text.back() == '_') text.pop_back();
        g_kb_text = text;
        // typed characters, put in by its own functions (its key handler only takes the keys a profile's name may have)
        const bool pw = IsPw(g_up);
        if (pw) {  // a password: what the keyboard's own keys put in kept here, a star shown for each
            if (text.size() < g_kb_secret.size()) g_kb_secret.resize(text.size());  // erased
            size_t k = 0;
            while (k < text.size() && k < g_kb_secret.size() && text[k] == '*') k++;
            if (k < text.size()) {
                g_kb_secret = g_kb_secret.substr(0, k) + text.substr(k);
                for (size_t i = k; i < text.size(); i++) AskAS(ctx, "back", "_root.virKB", {});
                for (size_t i = k; i < text.size(); i++) AskAS(ctx, "append", "_root.virKB", {"*"});
                g_kb_text = std::string(text.size(), '*');
            }
        }
        for (int c; (c = TypingTake()) != 0;) {
            if (c == 13) AskAS(ctx, "done", "_root.virKB", {});
            else if (c == 27) AskAS(ctx, "esc", "_root.virKB", {});
            else if (c == 8) {
                AskAS(ctx, "back", "_root.virKB", {});
                if (pw && !g_kb_secret.empty()) g_kb_secret.pop_back();
            } else if (c == 0x16) {  // Ctrl+V: the clipboard's text (what can't be typed left out)
                const std::string paste = net::PasteText();
                size_t n = 0;
                for (char ch : paste) {
                    if ((unsigned char)ch < 32 || (unsigned char)ch > 126) continue;
                    if (g_up == Pop::EnterOtp && !std::isdigit((unsigned char)ch)) continue;  // "123 456": its digits
                    if ((pw ? g_kb_secret.size() : g_kb_text.size()) >= EntryMax()) break;
                    if (pw) g_kb_secret += ch;
                    else g_kb_text += ch;
                    AskAS(ctx, "append", "_root.virKB", {pw ? "*" : std::string(1, ch).c_str()});
                    n++;
                }
                Speak(!n ? (paste.empty() ? "Nothing to paste." : "Nothing in the clipboard fits here.")
                         : pw ? ("Pasted. " + std::to_string(n) + " characters.").c_str()
                              : ("Pasted. " + g_kb_text).c_str());
            } else {
                if ((pw ? g_kb_secret.size() : g_kb_text.size()) >= EntryMax()) continue;  // full
                if (pw) g_kb_secret += char(c);
                else g_kb_text += char(c);
                AskAS(ctx, "append", "_root.virKB", {pw ? "*" : std::string(1, char(c)).c_str()});
            }
            if (c == 13 || c == 27) break;
        }
        return true;
    }
    const std::string text = IsPw(g_up) ? g_kb_secret : g_kb_text;
    g_kb_secret.clear();
    const bool ok = !TypingCancelled();
    g_kb = Kb::Off;
    TypingFree(false, false);
    if (ok) g_entry = text.substr(0, g_up == Pop::EnterOtp ? 64 : EntryMax());
    if (g_up == Pop::EnterOtp) {  // the digits only (the email shows the code in two halves)
        std::string digits;
        for (char c : g_entry)
            if (std::isdigit((unsigned char)c)) digits += c;
        g_entry = digits.substr(0, 6);
    }
    if (g_up == Pop::EnterCode || g_up == Pop::EnterFn)
        for (char& c : g_entry) c = char(std::toupper((unsigned char)c));
    if (g_up == Pop::EnterEmail)
        for (char& c : g_entry) c = char(std::tolower((unsigned char)c));
    LOGR("fn2: menus: the on-screen keyboard closed (%s, %d characters)", ok ? "done" : "cancel", int(g_entry.size()));
    LanButton(ok ? 0 : 1);
    AskAS(ctx, "goPlayOnline", "_root.gMainScreen", {});
    return true;
}

bool LanPopup() {
    if (Screen() != "MAINMENU" || !g_title_const) return false;
    if (g_pick) return false;  // a row picked: answered at the next tick
    if (g_swallow.exchange(false)) return false;
    const Pop what = g_chosen ? g_next : g_netplay_open.exchange(false) ? Pop::Choice : Pop::Quit;  // QUIT GAME's row
    g_chosen = false;
    g_next = Pop::None;
    if (what == Pop::None && g_rows_hidden) g_close = true;  // after a popup over our menu: the title's rows back
    if (what == Pop::None || net::LanLinked()) return false;
    if (IsReal(what) || g_menu_shown) {  // a real menu, or a popup after one: at the next tick (Present)
        g_present = what;
        return false;
    }
    if (IsEntry(what) && KbOn()) {  // typed on the game's keyboard, shown at the next tick (KbTick)
        g_up = what;
        Track(what);
        g_entry_up = false;
        g_dirty = false;
        if (g_kb != Kb::Loading) g_kb = Kb::Want, g_kb_wait = 0;
        return false;
    }
    const char *title = "LAN PLAY", *b0 = "", *b1 = "";
    std::string text;
    switch (what) {
    case Pop::Choice:
        title = "PLAY / QUIT", text = "PLAY ONLINE, OR CHOOSE LAN PLAY OR QUIT?", b0 = "ONLINE", b1 = "LAN PLAY / QUIT";
        break;
    case Pop::More:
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
    case Pop::Servers:
        title = "ONLINE";
        LoadServers();
        if (g_server > g_servers.size()) g_server = 0;
        if (g_server < g_servers.size()) {
            const Server& s = g_servers[g_server];
            text = "SERVER " + std::to_string(g_server + 1) + " OF " + std::to_string(g_servers.size()) + ": " +
                   (s.name.empty() ? s.address : Upper(s.name) + ", AT " + s.address) + ". PLAY ON IT, OR SEE THE NEXT?";
            b0 = "PLAY HERE", b1 = "NEXT";
        } else {
            text = g_servers.empty() ? "NO SERVERS SAVED YET. ADD ONE BY TYPING ITS ADDRESS?"
                                     : "ADD ANOTHER SERVER BY TYPING ITS ADDRESS?";
            b0 = "ADD SERVER", b1 = g_servers.empty() ? "BACK" : "NEXT";
        }
        break;
    case Pop::EnterAddr:
        title = "ADD SERVER";
        text = "SERVER ADDRESS: " + g_entry + "_   TYPE IT, OR USE THE D-PAD: UP AND DOWN PICK, RIGHT NEXT, LEFT ERASE.";
        b0 = "OK", b1 = "CANCEL";
        break;
    case Pop::Contacting:
        title = "ONLINE", text = "CONTACTING THE SERVER AT " + g_server_addr + "...", b0 = "CANCEL", b1 = "KEEP WAITING";
        break;
    case Pop::EnterEmail:
        title = "SIGN IN";
        text = "YOUR EMAIL ADDRESS: " + g_entry + "_   TYPE IT, OR USE THE D-PAD: UP AND DOWN PICK, RIGHT NEXT, LEFT ERASE.";
        b0 = "OK", b1 = "CANCEL";
        break;
    case Pop::EnterNick:
        title = "NEW PLAYER";
        text = "NEW HERE? PICK A NICKNAME, WHAT OTHERS SEE YOU AS ON THIS SERVER: " + g_entry +
               "_   3 TO 16 LETTERS, NUMBERS, SPACES, DOTS, DASHES OR UNDERSCORES.";
        b0 = "OK", b1 = "BACK";
        break;
    case Pop::EnterFn:
        title = "FN CODE";
        text = g_fn_note + "TYPE YOUR FN CODE: " + (g_entry.size() > 4 ? g_entry.substr(0, 4) + "-" + g_entry.substr(4) : g_entry) +
               "_   ITS EIGHT LETTERS AND NUMBERS ARE IN THE EMAIL FROM THE SERVER (CONTROL V PASTES). LOST IT? LEAVE IT EMPTY AND PRESS OK.";
        b0 = "OK", b1 = "CANCEL";
        break;
    case Pop::EnterPw: {
        title = "PASSWORD";
        text = g_fn_note + "YOUR PASSWORD: " + (g_show_pw ? g_entry : std::string(g_entry.size(), '*')) +
               "_   CONTROL R SHOWS OR HIDES IT. FORGOT IT? LEAVE IT EMPTY AND PRESS OK.";
        b0 = "OK", b1 = "CANCEL";
        break;
    }
    case Pop::NewPw:
    case Pop::NewPw2:
        title = "CHOOSE A PASSWORD";
        text = std::string(what == Pop::NewPw ? "CHOOSE A PASSWORD, 8 TO 64 CHARACTERS: " : "TYPE THE SAME PASSWORD AGAIN: ") +
               (g_show_pw ? g_entry : std::string(g_entry.size(), '*')) + "_   CONTROL R SHOWS OR HIDES IT.";
        b0 = "OK", b1 = "CANCEL";
        break;
    case Pop::EnterOtp:
        title = "EMAIL CODE";
        text = "TYPE THE SIX-DIGIT CODE FROM THE EMAIL SENT TO " + g_email + ": " + g_entry +
               "_   CONTROL V PASTES. NO EMAIL? LEAVE IT EMPTY AND PRESS OK FOR A NEW ONE.";
        b0 = "OK", b1 = "CANCEL";
        break;
    case Pop::Forgot:
        title = "PASSWORD";
        if (ServerFlags() & kfEmails) {
            text = "FORGOT YOUR PASSWORD? THE SERVER WILL EMAIL A CODE TO " + g_email + " SO YOU CAN CHOOSE A NEW ONE.";
            b0 = "SEND CODE", b1 = "BACK";
        } else {
            text = "THIS SERVER DOESN'T SEND EMAIL. ASK ITS OWNER TO RESET YOUR ACCOUNT.";
            b0 = "BACK", b1 = "BACK";
        }
        break;
    case Pop::MoveOver:
        title = "EMAIL SIGN-IN";
        text = ServerFlags() & kfEmails
                   ? "THIS SERVER IS MOVING TO EMAIL AND PASSWORD SIGN-IN. IT WILL EMAIL A CODE TO " + g_email +
                         ": TYPE IT, THEN CHOOSE A PASSWORD. YOU ONLY DO THIS ONCE."
                   : std::string("THIS SERVER IS MOVING TO EMAIL AND PASSWORD SIGN-IN. CHOOSE A PASSWORD FOR YOUR ACCOUNT. "
                                 "YOU'LL SIGN IN WITH YOUR EMAIL AND IT FROM NOW ON.");
        b0 = ServerFlags() & kfEmails ? "SEND CODE" : "CHOOSE ONE", b1 = "LEAVE";
        break;
    case Pop::OfferPw:
        title = "EMAIL SIGN-IN";
        text = "THIS SERVER NOW OFFERS PASSWORDS. SET ONE FOR YOUR ACCOUNT, SO YOU SIGN IN WITH YOUR EMAIL AND PASSWORD "
               "INSTEAD OF AN FN CODE?";
        b0 = "SET ONE", b1 = "LATER";
        break;
    case Pop::EnterGuest:
        title = "NICKNAME";
        text = "THIS SERVER NEEDS NO ACCOUNT. PICK A NICKNAME, WHAT OTHERS SEE YOU AS: " + g_entry +
               "_   3 TO 16 LETTERS, NUMBERS, SPACES, DOTS, DASHES OR UNDERSCORES.";
        b0 = "OK", b1 = "CANCEL";
        break;
    case Pop::LostCode:
        title = "FN CODE";
        if (ServerFlags() & 2) {
            text = "SEND A NEW FN CODE TO " + g_email + "? YOUR OLD CODE WILL STOP WORKING.";
            b0 = "SEND", b1 = "BACK";
        } else {
            text = "THIS SERVER DOESN'T EMAIL CODES YET. ASK ITS OWNER FOR A NEW FN CODE.";
            b0 = "BACK", b1 = "BACK";
        }
        break;
    case Pop::JoinOrAdmin:
        title = "ONLINE", text = "JOIN A FIGHT, OR OPEN THE ADMIN MENU?", b0 = "JOIN", b1 = "ADMIN";
        break;
    case Pop::Admin:
        title = "ADMIN";
        text = g_role == 2 ? "MANAGE THE PLAYERS, OR SET THE SERVER'S NAME AND WELCOME MESSAGE?" : "MANAGE THE PLAYERS?";
        b0 = "PLAYERS", b1 = g_role == 2 ? "SERVER" : "BACK";
        break;
    case Pop::Players:
        title = "PLAYERS";
        if (g_player < g_players.size()) {
            const Player& p = g_players[g_player];
            text = "PLAYER " + std::to_string(g_players_first + g_player + 1) + " OF " + std::to_string(g_players_total) + ": " +
                   p.nick + ", " + RoleName(p.role) + (p.flags & 2 ? ", ONLINE NOW" : "") + (p.flags & 1 ? ", BANNED" : "") +
                   ". CHOOSE WHAT TO DO, OR SEE THE NEXT?";
            b0 = "CHOOSE", b1 = "NEXT";
        } else {
            text = g_players_first + int(g_players.size()) < g_players_total ? "SEE MORE PLAYERS, OR GO BACK?"
                                                                             : "THAT'S EVERYONE. START AGAIN, OR GO BACK?";
            b0 = g_players_first + int(g_players.size()) < g_players_total ? "MORE" : "START AGAIN", b1 = "BACK";
        }
        break;
    case Pop::PlayerAct: {
        title = "PLAYERS";
        const auto acts = PlayerActions();
        text = acts.empty() ? std::string("NOTHING TO DO.") : acts[g_act % acts.size()].second;
        b0 = acts.empty() || acts[g_act % acts.size()].first == 0 ? "BACK" : "YES";
        b1 = "NEXT CHOICE";
        break;
    }
    case Pop::EnterServerName:
        title = "SERVER NAME";
        text = "THE SERVER'S NAME, AS PLAYERS SEE IT: " + g_entry + "_   EDIT IT, THEN OK.";
        b0 = "OK", b1 = "CANCEL";
        break;
    case Pop::EnterWelcome:
        title = "WELCOME MESSAGE";
        text = "A WELCOME MESSAGE PLAYERS HEAR AFTER SIGNING IN: " + g_entry +
               "_   EDIT IT, THEN OK. CLEAR IT TO HAVE NONE.";
        b0 = "OK", b1 = "CANCEL";
        break;
    case Pop::Fights:
        title = "JOIN";
        if (g_fight < g_fights.size()) {
            const Fight& f = g_fights[g_fight];
            text = "FIGHT " + std::to_string(g_fights_first + g_fight + 1) + " OF " + std::to_string(g_fights_total) + ", HOSTED BY " + f.nick +
                   (f.rules.empty() ? std::string() : ", " + f.rules) + ". JOIN IT, OR SEE THE NEXT?";
            b0 = "JOIN", b1 = "NEXT";
        } else if (g_fights.empty()) {
            text = "NO FIGHTS ARE WAITING ON THIS SERVER. LOOK AGAIN, OR GO BACK AND HOST ONE?";
            b0 = "LOOK AGAIN", b1 = "BACK";
        } else {
            text = g_fights_first + int(g_fights.size()) < g_fights_total ? "SEE MORE FIGHTS, OR GO BACK?"
                                                                           : "THAT'S ALL THE FIGHTS WAITING. LOOK AGAIN, OR GO BACK?";
            b0 = "LOOK AGAIN", b1 = "BACK";
        }
        break;
    case Pop::Asking:
        title = "ONLINE";
        text = g_ask == Ask::List       ? std::string("GETTING THE FIGHTS WAITING...")
               : g_ask == Ask::Players  ? std::string("GETTING THE PLAYERS...")
               : g_ask == Ask::Act || g_ask == Ask::SetServer || g_ask == Ask::Page ? std::string("ASKING THE SERVER...")
               : g_ask == Ask::Register ? "REGISTERING " + g_nick + "..."
               : g_ask == Ask::NewCode  ? "ASKING FOR A NEW FN CODE..."
               : g_ask == Ask::Check    ? "CHECKING " + g_email + "..."
               : g_ask == Ask::MailCode ? "ASKING THE SERVER TO EMAIL A CODE..."
               : g_ask == Ask::SetPw    ? std::string("SAVING YOUR PASSWORD...")
               : g_ask == Ask::CheckOtp ? std::string("CHECKING THE CODE...")
                                        : std::string("SIGNING IN...");
        b0 = "CANCEL", b1 = "KEEP WAITING";
        break;
    case Pop::Online:
        title = "ONLINE";
        text = (g_nick.empty() ? std::string() : "SIGNED IN AS " + g_nick + (g_role == 2 ? " (OWNER)" : g_role == 1 ? " (ADMIN)" : "") + ". ") +
               Upper(g_server_name.empty() ? g_server_addr : g_server_name) + ". " + std::to_string(g_server_players) +
               (g_server_players == 1 ? " PLAYER" : " PLAYERS") + " ON IT. " +
               (g_welcome.empty() ? std::string() : "THE SERVER SAYS: " + g_welcome + " ") +
               (g_role >= 1 ? "HOST A FIGHT, OR JOIN ONE OR OPEN THE ADMIN MENU?" : "HOST A FIGHT, OR JOIN ONE THAT IS WAITING?");
        b0 = "HOST", b1 = g_role >= 1 ? "JOIN / ADMIN" : "JOIN";
        g_welcome.clear();  // said once
        break;
    case Pop::EnterCode:
        title = "JOIN";
        text = "THE FIGHT'S CODE: " + g_entry + "_   TYPE ITS FOUR LETTERS, OR USE THE D-PAD: UP AND DOWN PICK, RIGHT NEXT, LEFT ERASE.";
        b0 = "JOIN", b1 = "BACK";
        break;
    case Pop::Message:
        title = "ONLINE", text = g_message, b0 = "OK", b1 = "OK";
        break;
    case Pop::EnterPage: {
        const std::string prompt = g_page_pick < g_page_rows.size() ? Upper(g_page_rows[g_page_pick].say) : std::string();
        { static std::string shown; shown = g_page_pick < g_page_rows.size() ? Upper(g_page_rows[g_page_pick].label) : std::string("ONLINE"); title = shown.c_str(); }
        text = prompt + (prompt.empty() ? "" : " ") + g_entry + "_";
        b0 = "SEND", b1 = "BACK";
        break;
    }
    case Pop::PageAsk:
        { static std::string shown; shown = g_page_pick < g_page_rows.size() ? Upper(g_page_rows[g_page_pick].label) : std::string("ONLINE"); title = shown.c_str(); }
        text = g_page_pick < g_page_rows.size() ? Upper(g_page_rows[g_page_pick].say) : std::string("ARE YOU SURE?");
        b0 = "YES", b1 = "NO";
        break;
    case Pop::UpdateAsk:
        title = "UPDATE", text = g_update_text, b0 = "UPDATE", b1 = "NOT NOW";
        break;
    case Pop::DiscardAsk:  // as the game's settings screens ask on B (settings.apt: gStdPopup, yes: _abandonSave)
        title = "SERVER SETTINGS", text = "UNSAVED CHANGES WILL BE LOST. CONTINUE?", b0 = "YES", b1 = "NO";
        break;
    case Pop::LeaveAsk:
        title = "ONLINE";
        text = (g_exit_lobby ? std::string("EXIT THE LOBBY OF ") : std::string("LEAVE ")) +
               (g_server_name.empty() ? std::string("THE SERVER") : Upper(g_server_name)) +
               (g_exit_lobby ? "? YOU GO BACK TO THE TITLE SCREEN." : "?") +
               " WHAT THE SERVER SET, SUCH AS ITS SONGS, GOES BACK TO YOUR OWN. YOU STAY SIGNED IN FOR NEXT TIME.";
        b0 = "YES", b1 = "NO";
        break;
    case Pop::WaitHost:
        if (g_online) {
            title = "ONLINE";
            text = g_code.empty() ? "SENDING YOUR FIGHT TO THE SERVER..."
                                  : "WAITING FOR SOMEONE TO JOIN. YOUR FIGHT IS IN THE SERVER'S JOIN LIST, HOSTED BY " + g_nick +
                                        ": " + LanRulesText() + ".";
        } else {
            text = "WAITING FOR A PLAYER TO JOIN. " + LanRulesText() + ".";
#ifdef _WIN32
            if (!g_address.empty()) text += " THIS PC: " + g_address;
#else
            if (!g_address.empty()) text += " THIS MAC: " + g_address;
#endif
        }
        b0 = "CANCEL", b1 = "KEEP WAITING";
        break;
    default:
        if (g_online) title = "ONLINE", text = "JOINING THE FIGHT HOSTED BY " + g_joining + "...";
        else text = "LOOKING FOR A FIGHT TO JOIN ON YOUR NETWORK.";
        b0 = "CANCEL", b1 = g_online ? "KEEP WAITING" : "KEEP LOOKING";
        break;
    }
    PopupText(0, title);
    PopupText(1, text);
    PopupText(2, b0);
    PopupText(3, b1);
    g_up = what;
    Track(what);
    g_entry_up = IsEntry(what);
    g_dirty = false;
    MenuPopupShown();
    return true;
}

// each title-menu frame with no session (lan_rules.cpp's tick): the typed keys, the server's answers, and the popup
// shown again when its text changed
// GAME MODES' NETPLAY row: B for the player (the screen's own way back), then NETPLAY opens at the title
void GameModesTick(X86Context& ctx) {
    static int wait = 0;
    if (Screen() == "GAMEMODES") {
        wait = 0;
        if (g_modes_a.exchange(false) && AskAS(ctx, "getSelectedIndex", "_root.gFM", {}) == "3" && !g_press_b) {
            LOGR("fn2: GAME MODES: NETPLAY");
            Speak("NETPLAY");
            MenuMuteNextScreen("MAINMENU");
            g_netplay_open = true;
            g_from_modes = true;
            g_press_b = 6;
        }
        return;
    }
    g_modes_a = false;
    if (Screen() != "MAINMENU") {
        g_netplay_open = g_from_modes = false;
        return;
    }
    static int back_wait = 0;
    if (g_lobby_return) {  // an online session over: the server's lobby again once the title menu has settled
        if (++back_wait < 20) return;
        back_wait = 0;
        g_lobby_return = false;
        LOGR("fn2: menus: back to the lobby of %s", g_server_addr.c_str());
        g_trail = {Pop::Choice, Pop::Servers};
        g_up = Pop::None;
        g_menu_row[Pop::Online] = 0;
        g_chosen = true;
        g_next = Pop::Online;
        LanCallAS(ctx, "goPlayOnline", "_root.gMainScreen");
        return;
    }
    back_wait = 0;
    if (!g_netplay_open) return;
    if (++wait < 20) return;  // the title menu settled first
    wait = 0;
    LanCallAS(ctx, "goPlayOnline", "_root.gMainScreen");
}

std::string MenuAskAS(X86Context& ctx, const char* fn, const char* path, std::initializer_list<const char*> args) {
    return AskAS(ctx, fn, path, args);
}
// the title menu of ours (menu_layer.cpp): up while none of these is
bool TitleIdle() {
    return g_up == Pop::None && !g_menu_shown && !g_rows_hidden && !g_netplay_open && g_present == Pop::None && g_press_b == 0;
}
bool TitleOwnMenuUp() { return g_menu_shown || g_netplay_open; }  // an online menu of ours over the title
void TitleNetplay(X86Context& ctx) {
    g_netplay_open = true;
    AskAS(ctx, "goPlayOnline", "_root.gMainScreen", {});
}
void TitleQuit(X86Context& ctx) {
    (void)ctx;
    // B pressed for the player: the title's own B asks the quit question (FN2_QUIT), as B on the title does. Called
    // straight, goPlayOnline could come back without asking (after a visit to the netplay menus), and the title menu
    // came back up each time
    g_chosen = false;
    g_press_b = 6;
}

// a SERVER SETTINGS switch stepped: create-a-champ's leftright sound, the screen shown again on that row, the value
// said (saved when the screen is left)
void SwitchMoved(X86Context& ctx, int row, int d) {
    const Act a = g_menu_rows[size_t(row)].act;
    SwitchStep(a, d);
    AskAS(ctx, "callGF", "_root.gMainScreen", {"PlayFeSfx", "id=leftright"});
    g_menu_row[Pop::ServerSet] = row;
    g_quiet_present = true;
    Present(ctx, Pop::ServerSet);
    g_quiet_present = false;
    Speak(SwitchValue(a).c_str());
}

void LanPopupTick(X86Context& ctx) {
    GameModesTick(ctx);
    if (const std::string note = ServerTracksNote(); !note.empty()) Speak(note.c_str());
    if (Screen() != "MAINMENU") {
        if (g_kb != Kb::Off) g_kb = Kb::Off, TypingFree(false, false);
        return;
    }
    if (KbTick(ctx)) return;
    std::deque<uint8_t> keys;
    {
        std::lock_guard<std::mutex> hold(g_keys_lock);
        keys.swap(g_keys);
    }
    // the game's own back sound ("cancel") out of a menu, as its screens play it (A on a row plays its forward itself)
    if (g_back_sfx.exchange(false)) AskAS(ctx, "callGF", "_root.gMainScreen", {"PlayFeSfx", "id=cancel"});
    const int lr = g_lr.exchange(0);
    if (g_host_x.exchange(false) && g_menu_shown && g_up == Pop::Fights) {
        AskAS(ctx, "callGF", "_root.gMainScreen", {"PlayFeSfx", "id=forward"});
        net::OnlineStop();
        g_online = true;
        g_private = false;
        LanRulesHost();  // the rules screen: hosting on the server starts there and the host waits on it
        return Present(ctx, Pop::None);
    }
    if (g_pick.exchange(false)) {  // A on a real menu's row
        const int row = std::atoi(AskAS(ctx, "getSelectedIndex", "_root.gFM", {}).c_str());
        g_menu_row[g_up] = row;
        // A on a switch saves what changed and goes back, as the game's settings screens (settings.apt: ADVANCE
        // saves, then the screen before); its typed rows (name, welcome) open their entry
        if (g_up == Pop::ServerSet && size_t(row) < g_menu_rows.size() && IsSwitch(g_menu_rows[size_t(row)].act)) {
            if (SwitchesChanged()) return Present(ctx, SaveSwitches());
            const Pop to = Back();
            return Present(ctx, to);
        }
        return Present(ctx, MenuPick(row));
    }
    if (lr && g_menu_shown && g_up == Pop::ServerSet) {
        const int row = std::atoi(AskAS(ctx, "getSelectedIndex", "_root.gFM", {}).c_str());
        if (size_t(row) < g_menu_rows.size() && IsSwitch(g_menu_rows[size_t(row)].act)) return SwitchMoved(ctx, row, lr);
    }
    if (g_close.exchange(false)) return Present(ctx, Pop::None);
    if (g_moved.exchange(false) && g_menu_shown) {
        const size_t row = size_t(std::atoi(AskAS(ctx, "getSelectedIndex", "_root.gFM", {}).c_str()));
        if (row < g_menu_rows.size())
            Speak((g_menu_rows[row].say.empty() ? g_menu_rows[row].text : g_menu_rows[row].say).c_str());
    }
    if (g_present != Pop::None) {
        const Pop p = g_present;
        g_present = Pop::None;
        return Present(ctx, p);
    }
    int press = -1;
    if (g_back.exchange(false) && IsMenu(g_up) && !g_menu_shown) press = 2;
    const bool popup_b = g_popup_b.exchange(false) && g_up != Pop::None && !IsMenu(g_up) && !IsReal(g_up) && !g_entry_up;
    if (popup_b) press = 1;  // its second button  // (a real menu's B comes through goCareer)
    for (uint8_t k : keys) {
        if (press >= 0) break;
        if (!Entering()) break;
        if (k == 13) press = 0;
        else if (k == 27) press = 1;
        else if (k == 8) Erase();
        else if (k == 0x80) Cycle(1);
        else if (k == 0x81) Cycle(-1);
        else if (k == 0x82) {
            Typed(EntrySet()[0]);
        } else if (k == 0x16) Paste();  // Ctrl+V
        else if (k == 0x12) ShowPw();  // Ctrl+R
        else Typed(char(k));
        if (press >= 0) break;
    }
    if (press >= 0) {  // Enter or Escape: the popup's button, as if pressed
        LanCallAS(ctx, "close", "_root.gStdPopup");
        if (press == 2) g_backed = std::chrono::steady_clock::now();
        LanButton(press);
        if (popup_b) g_backed = std::chrono::steady_clock::now();  // the game's B, if it takes it too
        LanCallAS(ctx, "goPlayOnline", "_root.gMainScreen");
        return;
    }
    std::string name, code, why;
    int players = 0;
    Pop show = Pop::None;
    if (g_up == Pop::Asking) {
        std::vector<uint8_t> answer;
        const int st = net::OnlineAnswer(answer, why);
        if (st > 0) {
            show = Answered(answer);
            if (show == Pop::Online) net::OnlineStop();
        } else if (st < 0) {
            g_ask = Ask::None;
            g_message = Upper(why) + ".";
            g_message_next = Pop::None;
            net::OnlineStop();
            show = Pop::Message;
        }
    } else if (g_up == Pop::Contacting || g_up == Pop::WaitHost || g_up == Pop::WaitJoin) {
        const int st = g_online || g_up == Pop::Contacting ? net::OnlineState(name, players, code, why) : 0;
        if (st < 0) {
            g_message = Upper(why) + ".";
            net::OnlineStop();
            show = Pop::Message;
        } else if (g_up == Pop::Contacting && st > 0) {
            g_server_name = name, g_server_players = players;
            g_key = net::OnlineServerKey();
            g_server_flags = net::OnlineFlags();
            g_server_classic = net::OnlineClassic();
            g_server_flags2 = net::OnlineFlags2();
            {  // the server's own songs: fetched when its owner has them on (server_tracks.cpp)
                std::string host = g_server_addr;
                uint16_t port = 41960;
                if (const size_t colon = host.rfind(':'); colon != std::string::npos) {
                    port = uint16_t(std::atoi(host.c_str() + colon + 1));
                    host.resize(colon);
                }
                if (!host.empty() && port) ServerTracksSync(host, port, (g_server_flags2 & kf2Tracks) != 0);
            }
            SaveServer();
            Speak(("Connected to " + name + ".").c_str());
            g_entry = g_email;
            g_fn_note.clear();
            g_show_pw = false;
            if (ServerFlags() & kfGuests) g_entry = g_nick, show = Pop::EnterGuest;  // no accounts: a nickname
            else show = !g_pass.empty() ? AskResume() : Pop::EnterEmail;  // a saved login pass: signed in at once
        } else if (g_up == Pop::WaitHost && g_online && code != g_code) {
            g_code = code;
            show = Pop::WaitHost;
        }
    }
    if (Entering() && g_dirty && std::chrono::steady_clock::now() - g_typed > std::chrono::milliseconds(700))
        show = g_up;
    if (show == Pop::None) return;
    LanCallAS(ctx, "close", "_root.gStdPopup");
    g_up = Pop::None;
    g_chosen = true;
    g_next = show;
    LanCallAS(ctx, "goPlayOnline", "_root.gMainScreen");
}

// AptCb_Text (0xCCCE0, access_hooks.cpp) is about to set a text field (obj +0x54, its string ID): the popup's four
// items are the IDs $FN2POP0..3, swapped for our buffers for the call, so each popup shows the texts LanPopup wrote.
// Returns the field's own string, to put back after the call (0: not ours).
uint32_t PopupTextSet(uint32_t obj, const char* id) {
    const char* ours = !std::strcmp(id, "$FN2LAN")   ? "QUIT GAME"  // the sixth title row
                       : !std::strcmp(id, "$FN2NET") ? "NETPLAY"    // GAME MODES' fourth row
                       : !std::strcmp(id, "$FN2CT")  ? "CUSTOM TRACKS"  // My Corner's fourth row (custom_tracks_screen.cpp)
                       : !std::strcmp(id, "$FN2CTR") ? "RANDOM, CUSTOM TRACKS ON"  // EA TRAX's third play style (the same)
                       : !std::strcmp(id, "$FN2OFF") ? "OFF"  // CUSTOM TRACKS' top row (the same)
                       : !std::strcmp(id, "$FN2ON")  ? "ON"
                       : !std::strcmp(id, "$FN2GT")  ? "GAME TYPE"  // the LAN rules screen's first row
                       : !std::strcmp(id, "$FN2GT0") ? "REGULAR"
                       : !std::strcmp(id, "$FN2GT1") ? "HARD HITS"
                                                     : nullptr;
    if (ours) {
        const uint32_t own = kernel::R32(obj + 0x54);
        kernel::W32(obj + 0x54, OurText(ours));
        return own;
    }
    if (!std::strncmp(id, "$FN2M", 5) && (!std::strcmp(id + 5, "T") || (id[5] >= '0' && id[5] <= '8' && !id[6]))) {
        const size_t i = size_t(id[5] - '0');
        const std::string text = id[5] == 'T' ? g_menu_title : i < g_menu_rows.size() ? g_menu_rows[i].text : std::string();
        const uint32_t own = kernel::R32(obj + 0x54);
        kernel::W32(obj + 0x54, OurText(text));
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
    if (g_online) {
        g_code.clear();
        if (!net::OnlineHost(g_server_addr, LanRulesText())) {
            Speak("Online play could not start.");
            return false;
        }
        g_chosen = true;
        g_next = Pop::WaitHost;
        return true;
    }
    if (!net::LanHost(g_address)) {
        Speak("LAN play could not start: the network port is in use.");
        return false;
    }
    g_chosen = true;
    g_next = Pop::WaitHost;
    return true;
}

// the rules screen came up (lan_rules.cpp): the host waits there, so hosting starts now, with no popup
bool g_rules_hosting = false;
bool g_rules_listed = false;
void LanRulesHostStart() {
    g_rules_hosting = g_rules_listed = false;
    if (g_online) {
        g_code.clear();
        if (!net::OnlineHost(g_server_addr, LanRulesText(), g_private)) {
            Speak("Online play could not start.");
            return;
        }
        Speak(g_private ? "Hosting a private fight. Asking the server for its code." : "Hosting. Sending your fight to the server.");
    } else {
        if (!net::LanHost(g_address)) {
            Speak("LAN play could not start: the network port is in use.");
            return;
        }
        Speak(("Hosting on the LAN. Waiting for a player to join." +
               (g_address.empty() ? std::string() : " This PC: " + g_address + "."))
                  .c_str());
    }
    g_rules_hosting = true;
}
// each frame on the rules screen while hosting: the server's answer said once
void LanRulesHostTick() {
    if (!g_rules_hosting || !g_online) return;
    std::string name, code, why;
    int players = 0;
    const int st = net::OnlineState(name, players, code, why);
    if (st < 0) {
        Speak((why + ". Press B to go back.").c_str());
        net::OnlineStop();
        g_rules_hosting = false;
    } else if (!code.empty() && code != g_code) {
        g_code = code;
        if (g_private) {  // said again if the server gives a new one; copied for pasting into a message
            const bool copied = net::CopyText(code);
            Speak(("Your private fight's code is " + Spelled(code) + "." + (copied ? " It is copied, ready to paste." : "") +
                   " Give it to the player you want to fight. Waiting for them to join.")
                      .c_str());
        } else if (!g_rules_listed) {
            Speak("Your fight is in the server's join list. Waiting for someone to join.");
        }
        g_rules_listed = true;
    }
}
// the rules screen closed with no session: hosting ends
void LanRulesHostStop() {
    if (!g_rules_hosting) return;
    g_rules_hosting = false;
    if (g_online) net::OnlineStop();
    else net::LanCancel();
    Speak(g_online ? "Online play cancelled." : "LAN play cancelled.");
}

// the session began (netplay.cpp closes the popup): no popup up any more
void LanMenuLinked() { g_up = g_next = Pop::None, g_chosen = false, g_entry_up = false, g_rules_hosting = false; }
// netplay.cpp: a session ended back on the title menu. An online one (hosted or joined on a server, signed in) goes
// back to that server's lobby; true: it will
bool OnlineSessionOver() {
    if (!g_online || g_server_addr.empty() || g_nick.empty()) return false;
    g_lobby_return = true;
    MenuMuteNextScreen("MAINMENU");  // the lobby is read as it opens, not the title passed through
    MenuQuiet(1500);
    return true;
}
// the bsearch hook below: the sound goOnline plays after a button (its forward) is left out when the button opened a
// prompt or a message: those play the popup's own sound (helpin) as they show
std::atomic<int64_t> g_button_at{0};
bool MuteForward() {
    const int64_t at = g_button_at.exchange(0);
    if (!at) return false;
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count();
    return now - at < 200 && g_chosen && g_next != Pop::None && !IsReal(g_next);
}
// the reader (access_menu.cpp): our menu says its own rows (on a move: the row the focus manager has, next tick)
bool OwnMenuUp() { return g_menu_shown; }
void OwnMenuMoved() { g_moved = true; }
// the bsearch hook below: the keyboard closed
void KbClosed() {
    if (g_kb == Kb::Shown) g_kb_closed = true;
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
        if (name == "FN2_CUSTOMTRAX") fn2::CustomTracksScreenEnter();
        if (name == "FN2_VKBOPEN" || name == "FN2_VKBCLOSE") fn2::TypingEvent(name);
        if (name == "FN2_VKBCLOSE") fn2::KbClosed();
        if (name == "PlayFeSfx" && fn2::MuteForward()) {  // A that opens a prompt: its own sound (helpin), no forward
            static uint32_t own = 0;
            if (!own) {
                own = mem::AllocSystem(32);
                kernel::W32(own, own + 4);
                std::memcpy(kernel::HostPtr(own + 4), "Apt_IsDemoEnabled", 18);  // a question with no effect
            }
            kernel::W32(ctx.esp + 4, own);
            __imp__sub_00260D54(ctx, base);
            kernel::W32(ctx.esp + 4, key);
            return;
        }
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
