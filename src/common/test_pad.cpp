// FN2_PAD_FILE=path (tests, on Windows too: GPU-VM's injected keys do not reach the game): controller 1 holds what the
// file names while it names them, read again every 6 polls. Words: A B X Y BLACK WHITE LT RT UP DOWN LEFT RIGHT START
// BACK LS RS (stick clicks), LSL LSR LSU LSD and RSL RSR RSU RSD (a stick pushed fully; Fight Night punches with the
// right stick). SHOT takes a screenshot (as F12, Windows only) each time it appears in the file. SET:key=value (the README's
// shots, one paused replay frame at each setting) changes a setting at once, not saved, each time it appears: render
// (percent), msaa (0-3), edge (off fxaa smaa), sharpen (percent), aspect (0 screen, 1 4:3, 2 16:9, 3 fill), hud (0 1).
// CHARS:text types text into an online popup's box (as the keyboard would), once each time it appears; OKKEY and
// CANCELKEY press Enter and Escape there. TAP:NAME:n (any n, to tell taps apart) presses NAME for 4 polls, once.
#include <algorithm>
#include <cstring>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "core/input.h"

namespace fn2 {

extern bool hide_hud;  // hud.cpp
void MenuMouse(input::Pad& pad);  // menu_mouse.cpp
void KeyboardMousePad(input::Pad& pad);  // punch_input.cpp: the mouse as the stick, the punch keys
bool EnterKeyDown();                     // punch_input.cpp: Enter held, in the game's window

void PcSettingsKey(input::Pad& pad);  // src/game/menus.cpp
void MenuLayerPad(input::Pad& pad);   // src/game/menu_layer.cpp
void MyCornerPad(input::Pad& pad);    // src/game/custom_tracks_screen.cpp
void TypingPad(input::Pad& pad);      // src/game/typing.cpp
bool MoviePlaying();  // src/game/movies.cpp
bool InputTrace();    // src/game/controls.cpp
namespace net {
void NetPad(int port, input::Pad& pad);  // src/game/netplay.cpp: a LAN game's two controllers
}

namespace {
void FilePad(input::Pad& pad);
}

std::string Screen();  // src/game/screens.cpp: the front end screen last opened, empty before the main menu

namespace {
std::atomic<bool> g_title_passed{false};
}

// the front end's APT commands (src/game/access_hooks.cpp): "PlayFeSfx?id=start" is the title taking START
void FrontEndCommand(const char* cmd) {
    if (!g_title_passed && !std::strncmp(cmd, "PlayFeSfx?id=start", 18)) {
        g_title_passed = true;
        LOGR("fn2: PRESS START passed: Enter is A again");
    }
}

// Enter is START at the start: through the intro movies and on PRESS START, where the keyboard's START (Escape) is
// not what anyone reaches for. Enter there (A on the keyboard) is START in its place until the title takes it (its
// start sound); then Enter is A again, for the autosave popup that follows and the menus. A controller's own A is left
// as the game has it (not START: the owner, 2026-12-20, wants START to be what passes the title, as on the console).
void EnterStart(input::Pad& pad) {
    if (g_title_passed) return;
    if (!Screen().empty()) {  // a menu screen opened (the title passed some other way)
        g_title_passed = true;
        return;
    }
    if (EnterKeyDown() && pad.analog[0] >= 128) {
        pad.buttons |= uint16_t(1u << input::kStart);
        pad.analog[0] = 0;
    }
}

// A front end movie that may be skipped ("bypass=1": EA Extras' tutorials, the intro) ends at the first poll that finds
// a button down, and the A (Enter) that chose it is often still down then: the movie ended at once (the owner,
// 2026-12-12: the tutorial videos never play; the log: cab.nfx playing, ended 16 ms later, A held). So whatever is held
// as a movie starts is left out until it is let go; a new press still skips it.
void MovieHeld(int port, input::Pad& pad) {
    static bool was[4] = {};
    static uint16_t buttons[4] = {};
    static uint8_t analog[4][8] = {};
    if (port < 0 || port > 3) return;
    const bool now = MoviePlaying();
    if (now && !was[port]) {
        buttons[port] = pad.buttons;
        for (int i = 0; i < 8; i++) analog[port][i] = pad.analog[i] >= 32 ? 1 : 0;
    }
    was[port] = now;
    if (!now) return;
    buttons[port] &= pad.buttons;  // let go: no longer held over
    pad.buttons &= uint16_t(~buttons[port]);
    for (int i = 0; i < 8; i++) {
        if (analog[port][i] && pad.analog[i] < 32) analog[port][i] = 0;
        if (analog[port][i]) pad.analog[i] = 0;
    }
}

void TestPad(int port, input::Pad& pad) {
    if (port == 0) {
        MenuMouse(pad);
        KeyboardMousePad(pad);
        FilePad(pad);
        MenuLayerPad(pad);
        MyCornerPad(pad);
        PcSettingsKey(pad);
        TypingPad(pad);
        EnterStart(pad);
    }
    net::NetPad(port, pad);
    MovieHeld(port, pad);
    if (MoviePlaying() && InputTrace()) {  // what the movie player sees (a movie that ends at once: input?)
        static std::string last[4];
        char line[160];
        std::snprintf(line, sizeof line, "port %d connected %d buttons %04X analog %u %u %u %u %u %u %u %u sticks %d %d %d %d",
                      port, int(pad.connected), unsigned(pad.buttons), pad.analog[0], pad.analog[1], pad.analog[2],
                      pad.analog[3], pad.analog[4], pad.analog[5], pad.analog[6], pad.analog[7], int(pad.lx), int(pad.ly),
                      int(pad.rx), int(pad.ry));
        if (port >= 0 && port < 4 && line != last[port]) last[port] = line, LOGR("fn2: during a movie, %s", line);
    }
}

void OnlineTypeTest(const std::string& text);  // src/game/menus.cpp

namespace {
void FilePad(input::Pad& pad) {
    static const char* path = std::getenv("FN2_PAD_FILE");
    if (!path || !*path) return;
    static int every = 0;
    static uint16_t buttons = 0;
    static uint8_t analog[8] = {};
    static int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    static bool shot = false;
    static int tap_polls = 0;
    static std::string tap;
    if (every++ % 6 == 0) {
        buttons = 0, lx = ly = rx = ry = 0;
        std::fill(std::begin(analog), std::end(analog), uint8_t(0));
        bool shot_now = false;
        std::vector<std::string> sets;
        if (std::FILE* f = std::fopen(path, "r")) {
            char w[96];
            while (std::fscanf(f, "%95s", w) == 1) {
                const std::string k = w;
                static const std::pair<const char*, int> kNames[] = {
                    {"UP", input::kUp},     {"DOWN", input::kDown}, {"LEFT", input::kLeft}, {"RIGHT", input::kRight},
                    {"START", input::kStart}, {"BACK", input::kBack}, {"LS", input::kLThumb}, {"RS", input::kRThumb},
                    {"A", input::kA},       {"B", input::kB},       {"X", input::kX},       {"Y", input::kY},
                    {"BLACK", input::kBlack}, {"WHITE", input::kWhite}, {"LT", input::kLT}, {"RT", input::kRT}};
                for (const auto& [name, c] : kNames)
                    if (k == name) {
                        if (c < input::kA) buttons |= uint16_t(1u << c);
                        else analog[c - input::kA] = 255;
                    }
                if (k == "LSL") lx = -32767;
                if (k == "LSR") lx = 32767;
                if (k == "LSU") ly = 32767;
                if (k == "LSD") ly = -32767;
                if (k == "RSL") rx = -32767;
                if (k == "RSR") rx = 32767;
                if (k == "RSU") ry = 32767;
                if (k == "RSD") ry = -32767;
                if (k == "SHOT") shot_now = true;
                if (k.rfind("SET:", 0) == 0 || k.rfind("CHARS:", 0) == 0 || k.rfind("TAP:", 0) == 0) sets.push_back(k);
                if (k == "OKKEY" || k == "CANCELKEY") sets.push_back(k == "OKKEY" ? "CHARS:\r" : "CHARS:\x1b");
            }
            std::fclose(f);
        }
#ifdef _WIN32  // headless has REF pictures and the snap file instead
        if (shot_now && !shot) app::RequestScreenshot();
#endif
        shot = shot_now;
        static std::vector<std::string> sets_before;
        for (const std::string& kv0 : sets) {
            if (std::find(sets_before.begin(), sets_before.end(), kv0) != sets_before.end()) continue;
            if (kv0.rfind("TAP:", 0) == 0) {
                const size_t c = kv0.find(':', 4);
                tap = kv0.substr(4, c == std::string::npos ? std::string::npos : c - 4), tap_polls = 4;
                LOGR("fn2: FN2_PAD_FILE tap %s", tap.c_str());
                continue;
            }
            if (kv0.rfind("CHARS:", 0) == 0) {
                OnlineTypeTest(kv0.substr(6));
                continue;
            }
            const std::string kv = kv0.substr(4);
            const size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = kv.substr(0, eq), v = kv.substr(eq + 1);
            const uint32_t n = uint32_t(std::strtoul(v.c_str(), nullptr, 10));
            app::Settings& st = app::Get();
            if (key == "render") st.render_percent = n;
            else if (key == "msaa") st.msaa = n % 4;
            else if (key == "edge") st.fxaa = v == "fxaa", st.smaa = v == "smaa";
            else if (key == "sharpen") st.sharpen = std::min(n, 100u);
            else if (key == "aspect") st.aspect = n % 4;
            else if (key == "hud") hide_hud = n == 0;
            else continue;
            LOGR("fn2: FN2_PAD_FILE set %s", kv.c_str());
        }
        sets_before = sets;
    }
    if (tap_polls > 0) {
        tap_polls--;
        static const std::pair<const char*, int> kTaps[] = {
            {"UP", input::kUp}, {"DOWN", input::kDown}, {"LEFT", input::kLeft}, {"RIGHT", input::kRight},
            {"START", input::kStart}, {"BACK", input::kBack}, {"A", input::kA}, {"B", input::kB}, {"X", input::kX},
            {"Y", input::kY}};
        for (const auto& [name, c] : kTaps)
            if (tap == name) {
                if (c < input::kA) pad.buttons |= uint16_t(1u << c);
                else pad.analog[c - input::kA] = 255;
            }
    }
    pad.connected = true;
    pad.buttons |= buttons;
    for (int i = 0; i < 8; i++) pad.analog[i] = std::max(pad.analog[i], analog[i]);
    if (lx) pad.lx = lx;
    if (ly) pad.ly = ly;
    if (rx) pad.rx = rx;
    if (ry) pad.ry = ry;
}
}  // namespace

}  // namespace fn2
