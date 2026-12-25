// My Corner > CUSTOM TRACKS: the player's own songs (custom_tracks.cpp), each switched on or off, on the game's own
// EA TRAX screen in a mode of ours, as PC Settings borrows the Settings screen (pc_page.cpp).
//
// My Corner (screensfe/mycorner.apt, file size 134832) has three rows, OPTIONS, RECORD BOOK and EA TRAX, made by
// initGUI: menuarray = new Array(), its three items set one by one ($1201 $1202 $1203), m_mainMenu.show(menuarray),
// then each row's setOnInput(CROSS, goOptions / goRecordbook / goEATrax), then (DEMO_VERSION, never) two rows disabled.
// - The array's 26 bytes from 0x2062F: menuarray = [$1201, $1202, $1203, "$FN2CT"] by InitArray, a branch over the
//   rest. "$FN2CT" is constant 0x15 (a Trace-only "****" of callGF2), shown as CUSTOM TRACKS (menus.cpp PopupTextSet).
// - The DEMO_VERSION block's 24 bytes from 0x206B6: m_mainMenu["menuItem3"].setOnInput(CROSS, callGF2), the names
//   constants 0x1C and 0x1D (callGF2's Trace-only texts) renamed.
// - Down from EA TRAX wraps to OPTIONS (the focus manager's selectNextItem never reaches the fourth row; Up does): a
//   fresh Down there is taken from the pad (MyCornerPad) and the row selected by name on the APT player's next update
//   (MyCornerStep), with the cursor's sound, as a d-pad move.
// - callGF2 (deprecated, never called; its 224 bytes from 0x204E4): callGF("FN2_CUSTOMTRAX") (constant 0x16, renamed),
//   then goEATrax(), then a branch to its end.
// FN2_CUSTOMTRAX (the function table's lookup, menus.cpp) puts the EA TRAX screen that opens next in our mode.
//
// EA TRAX (screensfe/eatrax.apt): initGUI asks FEA_LoadTrax (0xC9300) for nNumTracks, nPlayStyle and each track's
// trackname and trackstatus (its rows Track0..Track8, on/off; the top row Playstyle, two choices), and START gives
// FEA_SaveTrax (0xC8EF0) "szSettings=<playstyle>,<status 0>,...". FEA_LoadTrax adds each value with 0xC9280 (a
// number) or 0x9E9D0 (a bool), thiscall on an entry {+4 the key, +8 the track's index or -1} with a pointer to the
// value, and names each song with 0x17EB50 (the now-playing names, custom_tracks.cpp). In our mode: the top row is
// CUSTOM TRACKS OFF / ON (eatrax.const items 106, 115, 116 pointed at $FN2CT, $FN2OFF, $FN2ON as the file is unpacked), then THE
// GAME'S OWN SONGS (off: custom songs only), the player's own songs (up to seven), CLASSIC LOADING SCREENS. Saving
// sets those and skips the game's save; X (FEA_PlayTrax, a song's preview) does nothing.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "core/input.h"
#include "game/access.h"
#include "game/custom_tracks.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace fn2 {
extern uint32_t classic_loading;  // classic_loading.cpp: 0 off, 1/2/3 10/20/30 s

namespace {
std::mutex g_lock;
bool g_mode = false;     // the EA TRAX screen is ours
bool g_loading = false;  // inside FEA_LoadTrax, in our mode
bool g_loading_game = false;  // inside FEA_LoadTrax, the game's own EA TRAX
int g_name = 0;          // the next trackname asked for
bool g_with_game = true;  // THE GAME'S OWN SONGS, kept while CUSTOM TRACKS is off
std::vector<OwnSong> g_songs;  // as the screen shows them

constexpr size_t kMostSongs = 8;  // nine rows: the game's songs, eight songs (a page)
// more than eight songs: pages of eight, flipped with the bumpers (CustomTracksPageTick). The last page shows the last
// eight songs, so every page fills the screen's rows (the game's screen has no scrolling)
size_t g_page = 0;
size_t Pages() { return g_songs.size() <= kMostSongs ? 1 : (g_songs.size() + kMostSongs - 1) / kMostSongs; }
size_t PageFirst() {
    if (g_songs.size() <= kMostSongs) return 0;
    return std::min(g_page * kMostSongs, g_songs.size() - kMostSongs);
}

std::string Upper(std::string name) {
    for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
    return name;
}
struct Row {
    std::string name;
    bool on;
};
std::vector<Row> Rows() {
    std::vector<Row> rows;
    rows.push_back({"THE GAME'S OWN SONGS", custom_tracks ? custom_tracks == 2 : g_with_game});
    const size_t first = PageFirst();
    for (size_t i = first; i < g_songs.size() && i < first + kMostSongs; i++) rows.push_back({Upper(g_songs[i].name), g_songs[i].on});
    return rows;
}

uint32_t Text(const std::string& s) {  // a string of ours in guest memory, one copy of each
    static std::map<std::string, uint32_t> made;
    auto it = made.find(s);
    if (it != made.end()) return it->second;
    const uint32_t va = mem::AllocSystem(uint32_t(s.size()) + 1);
    std::memcpy(kernel::HostPtr(va), s.c_str(), s.size() + 1);
    return made[s] = va;
}
void Point(uint32_t file, uint32_t item, const std::string& text) {
    const uint32_t at = file + 0x20 + item * 8;
    if (kernel::R32(at) != 1) return;
    kernel::W32(at + 4, Text(text) - file);
}
// a NUL-ended string in a .const file replaced in place by one no longer
bool Rename(uint32_t file, uint32_t size, const char* from, const char* to) {
    const size_t n = std::strlen(from) + 1;
    const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(file));
    for (uint32_t i = 0; i + n <= size; i++)
        if ((i == 0 || p[i - 1] == 0) && !std::memcmp(p + i, from, n)) {  // a whole string
            std::memset(kernel::HostPtr(file + i), 0, n);
            std::memcpy(kernel::HostPtr(file + i), to, std::strlen(to));
            return true;
        }
    return false;
}

struct Patch {
    uint32_t at;
    std::vector<uint8_t> was, now;
};
std::vector<uint8_t> Padded(std::initializer_list<uint8_t> head, size_t size) {
    std::vector<uint8_t> v(head);
    v.resize(size, 0x17);  // Pop, never reached
    return v;
}
bool Apply(uint32_t file, const std::vector<Patch>& patches) {
    for (const Patch& p : patches)
        for (size_t k = 0; k < p.was.size(); k++)
            if (kernel::G<uint8_t>(file + p.at + uint32_t(k)) != p.was[k]) {
                LOGR("custom tracks: a front end movie not patched: the bytes at %X are not as expected", p.at);
                return false;
            }
    for (const Patch& p : patches)
        for (size_t k = 0; k < p.now.size(); k++) kernel::G<uint8_t>(file + p.at + uint32_t(k)) = p.now[k];
    return true;
}

// EA TRAX's top row (Playstyle) given a third choice, custom tracks on (always random): its clip's set-up (the action at
// 0x9188 of eatrax.apt) makes m_arrText [$9802, $9801] and m_arrValues [0, 1] one member at a time, 32 bytes from
// 0x91B6; they are made by InitArray instead, [$9802, $9801, "$FN2CTR"] (ours by EA_PushString, a file offset as the
// movie's own) and [0, 1, 2], the rest filled with PushZero, Pop
constexpr uint32_t kTraxAptSize = 41049;
const char* const kCustomStyle = "$FN2CTR";  // a text ID: RANDOM, CUSTOM TRACKS ON (menus.cpp PopupTextSet)
void ThreeStyles(uint32_t apt) {
    const uint32_t ours = Text(kCustomStyle) - apt;
    std::vector<uint8_t> now = {0xa2, 0x09,                                                       // 'm_arrText'
                                0xa1, 0, 0, 0, uint8_t(ours), uint8_t(ours >> 8), uint8_t(ours >> 16),
                                uint8_t(ours >> 24),                                              // ours (at 0x91BC)
                                0xa2, 0x0b, 0xa2, 0x0a, 0xb5, 0x03, 0x42, 0x1d,                   // $9801, $9802: set
                                0xa2, 0x0c, 0xb5, 0x02, 0x5a, 0x59, 0xb5, 0x03, 0x42, 0x1d,       // m_arrValues [0,1,2]
                                0x59, 0x17, 0x59, 0x17};
    const std::vector<Patch> patches = {
        {0x91b6,
         {0xa2, 0x09, 0x59, 0x42, 0x1d, 0xae, 0x09, 0x59, 0xa2, 0x0a, 0x4f, 0xae, 0x09, 0x5a, 0xa2, 0x0b, 0x4f, 0xa2, 0x0c,
          0x59, 0x42, 0x1d, 0xae, 0x0c, 0x59, 0x59, 0x4f, 0xae, 0x0c, 0x5a, 0x5a, 0x4f},
         now}};
    if (!Apply(apt, patches)) return;
    LOGR("custom tracks: EA TRAX's play style has %s", kCustomStyle);
}

void MyCorner(uint32_t apt, uint32_t cst, uint32_t cst_size) {
    const std::vector<Patch> patches = {
        {0x2062f,
         {0xa2, 0x29, 0x59, 0xa2, 0x2a, 0x40, 0x3c, 0xae, 0x29, 0x59, 0xa2, 0x2b, 0x4f, 0xae, 0x29, 0x5a, 0xa2, 0x2c, 0x4f,
          0xae, 0x29, 0xb5, 0x02, 0xa2, 0x2d, 0x4f},
         {0xa2, 0x29, 0xa2, 0x15, 0xa2, 0x2d, 0xa2, 0x2c, 0xa2, 0x2b, 0xb5, 0x04, 0x42, 0x3c,  // menuarray = [...4]
          0x99, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x17, 0x17, 0x17, 0x17, 0x17}},  // to 0x20649
        {0x206b6,
         {0xae, 0x3d, 0x12, 0x9d, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x00, 0x59, 0xae, 0x23, 0xaf, 0x3a, 0xb2, 0x3e, 0x59,
          0xae, 0x23, 0xaf, 0x3c, 0xb2, 0x3e},
         {0xae, 0x1c, 0xae, 0x1f, 0xaf, 0x36, 0xb5, 0x02, 0xae, 0x23, 0xa2, 0x1d, 0x4e, 0xb2, 0x38,  // setOnInput
          0x99, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x17, 0x17}},
        {0x204e4,
         {0xa2, 0x15, 0x26, 0xa2, 0x16, 0x26},
         Padded({0xa2, 0x16, 0x5a, 0xb0, 0x47,                       // callGF("FN2_CUSTOMTRAX")
                 0x59, 0xb0, 0x3b,                                   // goEATrax()
                 0x99, 0x00, 0x00, 0x00, 0xd0, 0x00, 0x00, 0x00},  // to the end
                224)},
    };
    if (!Apply(apt, patches)) return;
    const bool ok = Rename(cst, cst_size, "**************************", "$FN2CT") &&
                    Rename(cst, cst_size, "callGF2 is deprecated!!!!!!!", "FN2_CUSTOMTRAX") &&
                    Rename(cst, cst_size, "Calling game function ", "callGF2") &&
                    Rename(cst, cst_size, " with parameters ", "menuItem3");
    LOGR("custom tracks: My Corner has CUSTOM TRACKS%s", ok ? "" : " (a constant not found)");
}
}  // namespace

std::string Screen();  // screens.cpp
std::string FrontEndCall(X86Context& ctx, const char* fn, const char* path,
                         std::initializer_list<const char*> args);  // menu_hover.cpp

namespace {
std::atomic<bool> g_on_eatrax{false};   // My Corner's EA TRAX row is the selected one
std::atomic<bool> g_to_fourth{false};   // a Down there to turn into the fourth row
}  // namespace

// controller 1's poll: a fresh Down on My Corner's EA TRAX row goes to the fourth row (MyCornerStep)
void MyCornerPad(input::Pad& pad) {
    static bool was = false, held = false;  // held: this press is ours until it is let go
    const bool down = (pad.buttons & (1u << input::kDown)) || pad.ly < -16000;
    const bool fresh = down && !was;
    was = down;
    if (!down) {
        held = false;
        return;
    }
    if (fresh && g_on_eatrax && Screen() == "MYCORNER") {
        held = true;
        g_to_fourth = true;
    }
    if (!held) return;
    pad.buttons &= uint16_t(~(1u << input::kDown));
    if (pad.ly < -16000) pad.ly = 0;
}

// the APT player's update (menu_hover.cpp): which My Corner row is selected; the fourth row selected when asked
void MyCornerStep(X86Context& ctx) {
    if (Screen() != "MYCORNER") {
        g_on_eatrax = false;
        g_to_fourth = false;
        return;
    }
    if (g_to_fourth.exchange(false)) {
        FrontEndCall(ctx, "callGF", "_root.gMainScreen", {"PlayFeSfx", "id=updown"});
        FrontEndCall(ctx, "selectItemByName", "_root.gFM", {"menuItem3"});
    }
    const std::string sel = FrontEndCall(ctx, "getSelectedItem", "_root.gFM", {});
    g_on_eatrax = sel.size() >= 9 && sel.compare(sel.size() - 9, 9, "menuItem2") == 0;
}

// a front end archive just unpacked (menus.cpp Edit): My Corner given its row, EA TRAX's texts ours in our mode
void CustomTracksScreens(uint32_t big, uint32_t size) {
    if (size < 16 || kernel::R32(big) != 0x46474942) return;  // "BIGF"
    auto be = [](uint32_t at) {
        const uint32_t v = kernel::R32(at);
        return (v >> 24) | ((v >> 8) & 0xFF00) | ((v << 8) & 0xFF0000) | (v << 24);
    };
    const uint32_t count = be(big + 8);
    uint32_t e = big + 16, apt = 0, apt_size = 0, cst = 0, cst_size = 0, trax = 0, trax_apt = 0;
    for (uint32_t i = 0; i < count && i < 64; i++) {
        const uint32_t off = be(e), len = be(e + 4);
        const std::string name = kernel::ReadCString(e + 8, 64);
        e += 8 + uint32_t(name.size()) + 1;
        if (name == "mycorner.apt") apt = big + off, apt_size = len;
        if (name == "mycorner.const") cst = big + off, cst_size = len;
        if (name == "eatrax.const") trax = big + off;
        if (name == "eatrax.apt" && len == kTraxAptSize) trax_apt = big + off;
    }
    if (apt && apt_size == 134832 && cst && cst_size == 2818) MyCorner(apt, cst, cst_size);
    if (trax) {
        std::lock_guard<std::mutex> hold(g_lock);
        if (!g_mode) {
            if (trax_apt) ThreeStyles(trax_apt);
            return;
        }
        // text IDs, as the game's own, so the screen reader finds the row (access_menu.cpp): CUSTOM TRACKS (menus.cpp
        // PopupTextSet), then its OFF and ON (IDs of their own: the rows' $2 and $1 are counted once by the reader)
        Point(trax, 106, "$FN2CT");
        Point(trax, 115, "$FN2OFF");
        Point(trax, 116, "$FN2ON");
    }
}

// callGF("FN2_CUSTOMTRAX"): CUSTOM TRACKS on My Corner, just before its goEATrax
void CustomTracksScreenEnter() {
    std::lock_guard<std::mutex> hold(g_lock);
    g_mode = true;
    g_songs = CustomTracksOwn();
    g_page = 0;
    LOGR("custom tracks: the CUSTOM TRACKS screen (%zu song%s of the player's own)", g_songs.size(),
         g_songs.size() == 1 ? "" : "s");
}

// each front end pad update (lan_rules.cpp): on the CUSTOM TRACKS screen with more than eight songs, the left bumper
// (white) or trigger, or the right bumper (black) or trigger, shows the page before or after: the rows' switches kept, the song rows renamed and
// set, the page said
std::string MenuAskAS(X86Context& ctx, const char* fn, const char* path, std::initializer_list<const char*> args);  // menus.cpp
void CustomTracksPageTick(X86Context& ctx) {
    static bool held_l = false, held_r = false;
    const input::Pad p = input::Poll(0);
    // white or LT, black or RT: the menus' page keys (Page Up / Shift+Tab, Page Down / Tab) are the triggers
    const bool l = p.analog[5] > 60 || p.analog[6] > 60, r = p.analog[4] > 60 || p.analog[7] > 60;
    const bool press_l = l && !held_l, press_r = r && !held_r;
    held_l = l, held_r = r;
    if (!press_l && !press_r) return;
    std::vector<std::pair<std::string, bool>> show;
    size_t page, pages, first;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        if (!g_mode || g_loading) return;
        pages = Pages();
        if (pages < 2) return;
        // the switches as the player left them
        const size_t was = PageFirst();
        for (size_t i = 0; i < kMostSongs && was + i < g_songs.size(); i++) {
            const std::string path = "_root.gMainScreen.Track" + std::to_string(i + 1);
            g_songs[was + i].on = MenuAskAS(ctx, "getValue", path.c_str(), {}) != "0";
        }
        g_page = press_r ? (g_page + 1) % pages : (g_page + pages - 1) % pages;
        page = g_page, first = PageFirst();
        for (size_t i = 0; i < kMostSongs && first + i < g_songs.size(); i++)
            show.push_back({Upper(g_songs[first + i].name), g_songs[first + i].on});
    }
    MenuQuiet(150);  // the rows' redraws are not a move
    for (size_t i = 0; i < show.size(); i++) {
        const std::string path = "_root.gMainScreen.Track" + std::to_string(i + 1);
        MenuAskAS(ctx, "setLabel", path.c_str(), {show[i].first.c_str()});
        MenuAskAS(ctx, "setValue", path.c_str(), {show[i].second ? "1" : "0"});
    }
    MenuAskAS(ctx, "callGF", "_root.gMainScreen", {"PlayFeSfx", "id=leftright"});
    char say[160];
    std::snprintf(say, sizeof say, "Page %zu of %zu, songs %zu to %zu. %s, %s", page + 1, pages, first + 1,
                  first + show.size(), show.empty() ? "" : show[0].first.c_str(), show.empty() || show[0].second ? "ON" : "OFF");
    Speak(say);
    LOGR("custom tracks: CUSTOM TRACKS page %zu of %zu", page + 1, pages);
}

// the now-playing names asked by FEA_LoadTrax in our mode: a row's name (custom_tracks.cpp's hook)
bool CustomTracksScreenName(std::string& title) {
    std::lock_guard<std::mutex> hold(g_lock);
    if (!g_mode || !g_loading) return false;
    const std::vector<Row> rows = Rows();
    title = g_name < int(rows.size()) ? rows[size_t(g_name)].name : std::string();
    g_name++;
    return true;
}
}  // namespace fn2

// FEA_LoadTrax
X86_EXTERN_FUNC(__imp__sub_000C9300);
X86_FUNC(sub_000C9300) {
    {
        std::lock_guard<std::mutex> hold(fn2::g_lock);
        fn2::g_loading = fn2::g_mode;
        fn2::g_loading_game = !fn2::g_mode;
        fn2::g_name = 0;
    }
    __imp__sub_000C9300(ctx, base);
    std::lock_guard<std::mutex> hold(fn2::g_lock);
    fn2::g_loading = fn2::g_loading_game = false;
}
// a number added to a reply: nNumTracks and nPlayStyle ours in our mode
X86_EXTERN_FUNC(__imp__sub_000C9280);
X86_FUNC(sub_000C9280) {
    {
        std::lock_guard<std::mutex> hold(fn2::g_lock);
        if (fn2::g_mode && fn2::g_loading) {
            const std::string key = kernel::ReadCString(kernel::R32(ctx.ecx + 4), 32);
            const uint32_t value = kernel::R32(ctx.esp + 4);
            if (key == "nNumTracks") kernel::W32(value, uint32_t(fn2::Rows().size()));
            if (key == "nPlayStyle") kernel::W32(value, fn2::custom_tracks != 0);
        }
        // the game's own: the third play style while custom tracks are on
        if (fn2::g_loading_game && fn2::custom_tracks &&
            kernel::ReadCString(kernel::R32(ctx.ecx + 4), 32) == "nPlayStyle")
            kernel::W32(kernel::R32(ctx.esp + 4), 2);
    }
    __imp__sub_000C9280(ctx, base);
}
// a bool added to a reply: each row's trackstatus ours in our mode
X86_EXTERN_FUNC(__imp__sub_0009E9D0);
X86_FUNC(sub_0009E9D0) {
    {
        std::lock_guard<std::mutex> hold(fn2::g_lock);
        if (fn2::g_mode && fn2::g_loading && kernel::ReadCString(kernel::R32(ctx.ecx + 4), 32) == "trackstatus") {
            const int i = int(kernel::R32(ctx.ecx + 8));
            const std::vector<fn2::Row> rows = fn2::Rows();
            kernel::G<uint8_t>(kernel::R32(ctx.esp + 4)) = i >= 0 && i < int(rows.size()) && rows[size_t(i)].on;
        }
    }
    __imp__sub_0009E9D0(ctx, base);
}
// FEA_SaveTrax (cdecl, a string by value: its length at +0, the text from +8): in our mode the rows kept, the game's
// save skipped
X86_EXTERN_FUNC(__imp__sub_000C8EF0);
X86_FUNC(sub_000C8EF0) {
    {
        std::unique_lock<std::mutex> hold(fn2::g_lock);
        if (fn2::g_mode) {
            const uint32_t n = std::min<uint32_t>(kernel::R32(ctx.esp + 4), 512);
            std::string text;
            for (uint32_t i = 0; i < n; i++) text += char(kernel::G<uint8_t>(ctx.esp + 12 + i));
            const size_t eq = text.find('=');
            std::vector<int> v;
            for (size_t p = eq == std::string::npos ? 0 : eq + 1; p <= text.size();) {
                const size_t c = text.find(',', p);
                v.push_back(std::atoi(text.substr(p, c == std::string::npos ? std::string::npos : c - p).c_str()));
                if (c == std::string::npos) break;
                p = c + 1;
            }
            const std::vector<fn2::Row> rows = fn2::Rows();
            if (v.size() >= 1 + rows.size()) {
                const bool on = v[0] != 0, with_game = v[1] != 0;
                fn2::g_with_game = with_game;
                fn2::custom_tracks = on ? (with_game ? 2 : 1) : 0;
                for (size_t i = 0, first = fn2::PageFirst(); first + i < fn2::g_songs.size() && i < fn2::kMostSongs; i++)
                    fn2::g_songs[first + i].on = v[2 + i] != 0;
                app::Save();
                LOGR("custom tracks: CUSTOM TRACKS saved (%s): mode %u", text.c_str(), fn2::custom_tracks);
                const std::vector<fn2::OwnSong> songs = fn2::g_songs;
                fn2::g_mode = false;
                hold.unlock();
                fn2::CustomTracksSetOwn(songs);  // saved and the songs refreshed
            } else {
                LOGW("custom tracks: CUSTOM TRACKS saved %zu values for %zu rows (%s): not kept", v.size(), rows.size() + 1,
                     text.c_str());
                fn2::g_mode = false;
            }
            ctx.esp += 4;  // ret
            return;
        }
        // the game's own: the third play style is custom tracks on, saved as RANDOM (custom songs play only so)
        const uint32_t n = std::min<uint32_t>(kernel::R32(ctx.esp + 4), 512);
        std::string text;
        for (uint32_t i = 0; i < n; i++) text += char(kernel::G<uint8_t>(ctx.esp + 12 + i));
        const size_t eq = text.find('='), first = eq == std::string::npos ? 0 : eq + 1;  // "<style>,<status 0>,..."
        if (first < text.size()) {
            const bool custom = text[first] == '2';
            if (custom) kernel::G<uint8_t>(ctx.esp + 12 + uint32_t(first)) = '1';
            const uint32_t was = fn2::custom_tracks;
            fn2::custom_tracks = custom ? (was ? was : (fn2::g_with_game ? 2 : 1)) : 0;
            if (fn2::custom_tracks != was) {
                LOGR("custom tracks: EA TRAX saved (%s): custom tracks %s", text.c_str(), custom ? "on" : "off");
                app::Save();
                hold.unlock();
                fn2::CustomTracksRefresh();
            }
        }
    }
    __imp__sub_000C8EF0(ctx, base);
}
// FEA_ExitTrax: the screen left (after a save too); the game's own exit kept (its menu music)
X86_EXTERN_FUNC(__imp__sub_000C8EC0);
X86_FUNC(sub_000C8EC0) {
    {
        std::lock_guard<std::mutex> hold(fn2::g_lock);
        fn2::g_mode = false;
    }
    __imp__sub_000C8EC0(ctx, base);
}
// FEA_PlayTrax: a song's preview, none in our mode
X86_EXTERN_FUNC(__imp__sub_000C8ED0);
X86_FUNC(sub_000C8ED0) {
    {
        std::lock_guard<std::mutex> hold(fn2::g_lock);
        if (fn2::g_mode) {
            ctx.esp += 4;
            return;
        }
    }
    __imp__sub_000C8ED0(ctx, base);
}
