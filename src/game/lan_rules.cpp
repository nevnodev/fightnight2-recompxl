// LAN PLAY's fight rules: HOST opens the game's own Settings screen (screensfe/settings) in a LAN mode, and START there
// keeps its first ten values (difficulty, rounds, round length, illegal blows, three knockdowns, saved by the bell, auto
// recovery, cutman (TCC), KO moment, fight stoppage) as the session's rules instead of saving them; the host then waits
// with those rules on its popup. The host's answer to a joiner carries them (netplay.cpp, LanHello). As the session's
// first frame runs, each copy reads its own settings (FEA_LoadSettings, its values seen by pc_page.cpp's hooks), keeps
// them, and applies them with the rules in place (FEA_SaveSettings only sets the values; the save to the disk is the
// screen's own SavePoint, not called here). When the session ends the copy's own values go back.
//
// The game's ActionScript is called by name through 0x19EDF0 (cdecl: name, 0, object path, count, string arguments),
// from the title menu's pad update (netplay.cpp), as the popup's goPlayNow is.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

extern void Speak(const char* utf8);  // access.cpp

namespace fn2 {
std::string Screen();          // screens.cpp
bool LanHostWait();            // menus.cpp: host and show the waiting popup at the next goPlayOnline
void LanPopupTick(X86Context& ctx);  // menus.cpp: the online popups' typing and answers
namespace net {
bool On();
}

namespace {
// FEA_SaveSettings' list, in its order (settings.apt's _SaveSettings); the first ten are the fight rules
const char* const kKeys[22] = {"nDifficulty",  "nNumRounds",    "nRoundLength", "bIllegalBlows", "b3Knockdown",
                               "nSavedBTB",    "bAutoRecovery", "bTCC",         "bKOMoment",     "bFightStoppage",
                               "nAudioType",   "nMusicVolume",  "nSpeechVolume", "nSfxVolume",   "nCrowdVolume",
                               "nCamera",      "bWidescreen",   "bCutscenes",   "bHud",          "bAutosave",
                               "bVibration",   "nLanguage"};
constexpr int kRules = 10;
constexpr int kHardHits = 10;  // the rules' own slot after them: the game type (the rules screen's Widescreen row, 16)

std::mutex g_lock;
bool g_open = false;     // HOST chosen: the Settings screen opens at the next title-menu frame
bool g_asked = false;    // and its opening was asked for
bool g_mode = false;     // the Settings screen is the LAN rules'
bool g_saved = false;    // START kept the rules: host when the title menu is back
int g_wait_frames = -1;  // frames until the waiting popup is asked for
bool g_loading = false;  // FEA_LoadSettings called by us
std::map<std::string, int> g_loaded;
int g_rules[kRules + 1] = {0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0};  // the session's (the host's choice, or the host's answer)
bool g_have_rules = false;
std::string g_own;       // this copy's own list, put back when the session ends
bool g_restore = false;

uint32_t Buf() {
    static uint32_t buf = 0;
    if (!buf) buf = mem::AllocSystem(1024);
    return buf;
}
// ActionScript by name: fn in the object at path, string arguments
uint32_t CallAS(X86Context& ctx, const char* fn, const char* path, std::initializer_list<const char*> args) {
    uint32_t at = Buf();
    auto put = [&](const char* s) {
        const uint32_t va = at;
        const size_t n = std::strlen(s) + 1;
        std::memcpy(kernel::HostPtr(va), s, n);
        at += uint32_t((n + 3) & ~size_t(3));
        return va;
    };
    std::vector<uint32_t> a = {put(fn), 0, path ? put(path) : 0, uint32_t(args.size())};
    for (const char* s : args) a.push_back(put(s));
    switch (a.size()) {
    case 4: return kernel::CallGuest(ctx, 0x19EDF0, {a[0], a[1], a[2], a[3]});
    case 5: return kernel::CallGuest(ctx, 0x19EDF0, {a[0], a[1], a[2], a[3], a[4]});
    default: return kernel::CallGuest(ctx, 0x19EDF0, {a[0], a[1], a[2], a[3], a[4], a[5]});
    }
}

std::string List(const std::map<std::string, int>& v) {
    std::string s = "szSettings=";
    for (int i = 0; i < 22; i++) {
        auto it = v.find(kKeys[i]);
        if (i) s += ',';
        s += std::to_string(it == v.end() ? 0 : it->second);
    }
    return s;
}

std::string Summary(const int* r) {
    static const int kRounds[] = {4, 6, 8, 10, 12, 15};
    const int rounds = kRounds[std::clamp(r[1], 0, 5)];
    const int minutes = std::clamp(r[2], 0, 2) + 1;
    if (r[kHardHits]) {
        std::string s = "HARD HITS";
        s += r[7] ? ", CUTMAN ON" : ", CUTMAN OFF";
        return s;
    }
    std::string s = std::to_string(rounds) + " ROUNDS OF " + std::to_string(minutes) + (minutes == 1 ? " MINUTE" : " MINUTES");
    s += r[4] ? ", THREE KNOCKDOWN RULE ON" : ", THREE KNOCKDOWN RULE OFF";
    s += r[7] ? ", CUTMAN ON" : ", CUTMAN OFF";
    s += r[3] ? ", ILLEGAL BLOWS ON" : ", ILLEGAL BLOWS OFF";
    s += r[9] ? ", STOPPAGES ON" : ", STOPPAGES OFF";
    return s;
}
}  // namespace

// LanButton's HOST: the rules screen first
void LanRulesHost() {
    std::lock_guard<std::mutex> hold(g_lock);
    g_open = true;
    g_asked = g_saved = false;
}

// the Settings screen being unpacked is the rules screen (menus.cpp patches its rows)
bool LanRulesOpening() {
    std::lock_guard<std::mutex> hold(g_lock);
    return g_open && g_asked;
}

bool LanRulesMode() {
    std::lock_guard<std::mutex> hold(g_lock);
    return g_mode;
}

// pc_page.cpp's hooks: a value FEA_LoadSettings adds to its reply (number or bool, through a pointer)
void LanRulesValue(const std::string& key, uint32_t ptr, bool is_bool) {
    std::lock_guard<std::mutex> hold(g_lock);
    // the rules screen's game type row is Widescreen's: its value ours while the screen loads
    if ((g_mode || (g_open && g_asked)) && !g_loading && key == "bWidescreen") {
        kernel::W32(ptr, uint32_t(g_rules[kHardHits]));
        return;
    }
    if (!g_loading) return;
    g_loaded[key] = is_bool ? int(kernel::G<uint8_t>(ptr) != 0) : int32_t(kernel::R32(ptr));
}

// FEA_SaveSettings in the rules screen: the rules kept, the game's settings left as they were
bool LanRulesSave(const std::string& text) {
    std::lock_guard<std::mutex> hold(g_lock);
    if (!g_mode) return false;
    const size_t eq = text.find('=');
    size_t p = eq == std::string::npos ? 0 : eq + 1;
    for (int i = 0; i < 22 && p <= text.size(); i++) {
        const int v = std::atoi(text.c_str() + p);
        if (i < kRules) g_rules[i] = v;
        if (i == 16) g_rules[kHardHits] = v != 0;
        const size_t c = text.find(',', p);
        if (c == std::string::npos) break;
        p = c + 1;
    }
    g_have_rules = g_saved = true;
    LOGR("fn2: LAN rules kept (%s): %s", text.c_str(), Summary(g_rules).c_str());
    return true;
}

// each screen as it comes up
void LanRulesScreen(const std::string& screen) {
    std::lock_guard<std::mutex> hold(g_lock);
    if (screen == "SETTINGS" && g_open) {
        g_open = g_asked = false;
        g_mode = true;
        LOGR("fn2: LAN rules: the Settings screen sets the LAN fight's rules");
        return;
    }
    if (!g_mode || screen == "SETTINGS") return;
    g_mode = false;
    if (screen == "MAINMENU" && g_saved) g_wait_frames = 20;  // initGUI first
    LOGR("fn2: LAN rules screen closed (%s)", g_saved ? "rules kept, hosting" : "cancelled");
}

// the host's rules for its answer; the joiner's from it
void LanRulesOut(int8_t* out) {
    std::lock_guard<std::mutex> hold(g_lock);
    for (int i = 0; i <= kRules; i++) out[i] = int8_t(g_rules[i]);
}
void LanRulesIn(const int8_t* in) {
    std::lock_guard<std::mutex> hold(g_lock);
    for (int i = 0; i <= kRules; i++) g_rules[i] = in[i];
    g_have_rules = true;
}
std::string LanRulesText() {
    std::lock_guard<std::mutex> hold(g_lock);
    return Summary(g_rules);
}

// the game's settings as FEA_LoadSettings gives them, in FEA_SaveSettings' order ("" when one could not be read)
std::string ReadOwn(X86Context& ctx) {
    {
        std::lock_guard<std::mutex> hold(g_lock);
        g_loaded.clear();
        g_loading = true;
    }
    CallAS(ctx, "callGF", "_root.gMainScreen", {"FEA_LoadSettings", ""});
    std::lock_guard<std::mutex> hold(g_lock);
    g_loading = false;
    for (const char* k : kKeys)
        if (!g_loaded.count(k)) return "";
    return List(g_loaded);
}

// the session's first frame (netplay.cpp's LanEnter): our own values kept, the session's rules applied
void LanRulesApply(X86Context& ctx) {
    ReadOwn(ctx);
    std::string own, mixed, summary;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        std::string missing;
        for (const char* k : kKeys)
            if (!g_loaded.count(k)) missing += std::string(" ") + k;
        if (!missing.empty()) {
            LOGR("fn2: LAN rules: some of our settings could not be read (%s), the rules not applied", missing.c_str());
            return;
        }
        own = g_own = List(g_loaded);
        auto v = g_loaded;
        for (int i = 0; i < kRules; i++) v[kKeys[i]] = g_rules[i];
        mixed = List(v);
        summary = Summary(g_rules);
        g_restore = own != mixed;
    }
    if (own == mixed) {
        LOGR("fn2: LAN rules: ours already (%s)", own.c_str());
    } else {
        CallAS(ctx, "callGF", "_root.gMainScreen", {"FEA_SaveSettings", mixed.c_str()});
        const std::string now = ReadOwn(ctx);
        LOGR("fn2: LAN rules applied (%s, ours %s): %s", mixed.c_str(), own.c_str(),
             now == mixed ? "in place" : ("the game now has " + now).c_str());
    }
    Speak(("Rules: " + summary + ".").c_str());
}

// the session's first frame, after the rules: Play Now's controller select, or Hard Hits'
void LanRulesStart(X86Context& ctx) {
    bool hard;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        hard = g_rules[kHardHits] != 0;
    }
    if (hard) {
        CallAS(ctx, "clear", "_root.gMainScreen.m_mainMenu", {});
        const uint32_t r = CallAS(ctx, "changeMainScreen", "_root.gSM", {"screensfe/hhcontrollerselect"});
        LOGR("net: LAN: Hard Hits' controller select -> %X", r);
    } else {
        const uint32_t r = CallAS(ctx, "goPlayNow", "_root.gMainScreen", {});
        LOGR("net: LAN: goPlayNow -> %X", r);
    }
}

// a session ended: our own values back at the next title-menu frame
void LanRulesEnd() {
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_restore) LOGR("fn2: LAN rules: our own settings go back");
}

// menus.cpp: ActionScript by name, no arguments
uint32_t LanCallAS(X86Context& ctx, const char* fn, const char* path) { return CallAS(ctx, fn, path, {}); }

// each title-menu pad update with no session (netplay.cpp)
void LanRulesTick(X86Context& ctx) {
    LanPopupTick(ctx);
    bool open = false, wait = false;
    std::string restore;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        const bool title = Screen() == "MAINMENU";
        if (g_restore && !net::On() && title) restore = g_own, g_restore = false;
        if (g_open && !g_asked && title) open = g_asked = true;
        if (g_wait_frames > 0 && --g_wait_frames == 0) wait = true;
    }
    if (!restore.empty()) {
        CallAS(ctx, "callGF", "_root.gMainScreen", {"FEA_SaveSettings", restore.c_str()});
        const std::string now = ReadOwn(ctx);
        LOGR("fn2: LAN rules: our own settings back (%s): %s", restore.c_str(),
             now == restore ? "in place" : ("the game now has " + now).c_str());
    }
    if (open) {
        const uint32_t a = CallAS(ctx, "clear", "_root.gMainScreen.m_mainMenu", {});
        const uint32_t b = CallAS(ctx, "changeMainScreen", "_root.gSM", {"screensfe/settings"});
        LOGR("fn2: LAN rules: clear -> %X, changeMainScreen(settings) -> %X", a, b);
    }
    if (wait && Screen() == "MAINMENU" && LanHostWait()) {
        const uint32_t r = CallAS(ctx, "goPlayOnline", "_root.gMainScreen", {});
        LOGR("fn2: LAN rules: hosting, the waiting popup -> %X", r);
    }
}
}  // namespace fn2
