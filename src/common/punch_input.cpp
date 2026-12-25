// Keyboard and mouse punching for controller 1.
//
// The mouse in a fight (GameInfo::mouse_direct: the runtime leaves the mouse to this file). Two ways, by the
// mouse_punch setting:
//   0 "Stick speed" (default): how fast the mouse moves is how far the stick is pushed, the way the SDK's mouse look
//     always did, and the stick points the way the mouse moves. Once a stroke is under way the stick stays out (the
//     push it reached fading slowly) for as long as the mouse keeps moving, even slowly, so a hook or uppercut's roll
//     round the rim is one stroke: it drops to the middle only when the mouse stops (kStopMs).
//   1 "Stick position" (for trackpads): the mouse moves a point on the stick's face. A stroke up-left is the stick
//     pushed up-left and held there while the finger rests; sweeping round from the left to the top is the stick
//     rolled round its rim, as Total Punch Control's hooks and uppercuts ask. When the mouse stops for kRestMs the stick
//     springs back to the middle, so a punch is one stroke and a pause. Strokes past the rim slide along it.
//
// Punch keys, by controller 1's configuration (My Corner > Options > Controls; src/game/controls.cpp reads it):
//   CONFIG 3 to 6 (button punches): U X (left straight), I Y (right straight), J A (left hook), K B (right hook),
//     M X+A (left uppercut), comma Y+B (right uppercut), each held for at least kButtonSteps of the game's steps.
//     With Space, the punch's stick motion instead (the right stick's Total Punch Control, haymakers included; on
//     CONFIG 5 and 6 the stick only punches with RT, "PUNCH", held, so RT is held through it).
//   CONFIG 1 and 2 (Total Punch Control): each key plays its punch's stick motion (kPaths); with Space the haymaker's.
//   Shift is LT in every configuration already (lean, body punches; default_keys), so Shift with a key goes to the body.
// A key bound to something else in Controls keeps that binding. Nothing while the on-screen keyboard is open.
//
// FN2_MOUSE_FILE=path: a scripted mouse and punch keys for tests (see Script below); FN2_INPUT_TRACE logs what the game
// made of it (src/game/controls.cpp).
//
// Netplay: all of this becomes controller 1's report before net::NetPad, so the other copy is sent the stick and
// buttons as they came out, not the mouse or the keys: both copies see the same input.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>  // the Mac build's is platform/sdl/windows.h (GetAsyncKeyState through SDL)

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"

namespace fn2 {

uint32_t mouse_punch = 0;           // the setting: 0 stick speed (the old way), 1 stick position
bool punch_keys = true;             // the setting: the punch keys play punches
bool KeyboardTypingOpen();          // src/game/typing.cpp: the on-screen keyboard takes the keys
void TypingInject(uint8_t c);       // src/game/typing.cpp: a character as if typed (the script's "type")
int ControllerConfig(int port);     // src/game/controls.cpp: CONFIG 1-6 as 0-5, -1 unknown
bool InFight();                     // src/game/ultrawide.cpp: a fight, not the front end's menus
constexpr uint16_t kMenuHelpKey = 'H';  // Y out of a fight (Help); buttons.cpp draws it on the menus' Y
void SetControllerConfig(int port, int config);  // src/game/controls.cpp: tests only
uint32_t FightInputSteps();         // src/game/controls.cpp: the fight's input steps so far

namespace {
using Clock = std::chrono::steady_clock;
float Ms(Clock::duration d) { return std::chrono::duration<float, std::milli>(d).count(); }

constexpr float kFullRate = 2400.0f;  // counts a second at 100% sensitivity that are a full push (core/input.cpp)

// --- the scripted mouse and keys (FN2_MOUSE_FILE) -----------------------------------------------------------------
// One command a line, run in order from the first poll in a fight (or at once after "now"):
//   rest MS               nothing for MS milliseconds
//   move DX DY MS         the mouse moves DX, DY counts (y up) evenly over MS milliseconds
//   arc DEG0 DEG1 R MS    the mouse moves along a circle's arc of radius R counts, from angle DEG0 to DEG1 (0 right,
//                         90 up), over MS: its velocity turns as a hook's or an uppercut's roll does
//   key K[+K..] MS        punch keys held for MS: U I J K M COMMA CTRL SHIFT, RCTRL, SPACE and N0-N9 (number pad)
//   mode N                the mouse_punch setting (0 speed, 1 position)
//   config N              controller 1's configuration, CONFIG N (1-6), as if picked in Controls
//   stick X Y MS          the right stick held at X, Y (-1 to 1, y up) for MS, for trying out stick motions
//   walk X Y              the left stick held at X, Y from now on (0 0 lets go), to close in on the other boxer
//   log TEXT              a "kbm: script" line in the log
//   sweep DEG0 DEG1 V MS  the mouse moves at V counts a second, its direction turning evenly from DEG0 to DEG1
//   waitvkb               wait until the on-screen keyboard is open
//   type TEXT             TEXT typed on the PC keyboard into the on-screen keyboard
//   char N                the character N typed (8 Backspace, 13 Enter, 27 Escape)
//   now                   start without waiting for a fight
struct Command {
    std::string op;
    float a = 0, b = 0, c = 0, ms = 0;
    std::string text;
};
struct Script {
    std::vector<Command> cmds;
    size_t at = 0;
    bool loaded = false, started = false, wait_fight = true, done = false;
    Clock::time_point cmd_start;
    float sent_x = 0, sent_y = 0;  // counts given out of the current move
    uint32_t keys = 0;             // ScriptKey bits held
    std::vector<uint16_t> vks;     // other keys held, by virtual key (RCTRL, N0-N9: the number pad)
    float walk_x = 0, walk_y = 0;  // "walk": the left stick, held until changed
    bool stick = false;            // "stick": the right stick set outright
    float stick_x = 0, stick_y = 0;
};
Script g_script;
std::mutex g_script_lock;
enum ScriptKey : uint32_t { kSkU = 1, kSkI = 2, kSkJ = 4, kSkK = 8, kSkM = 16, kSkComma = 32, kSkCtrl = 64, kSkShift = 128 };

bool ScriptOn() {
    static const char* path = std::getenv("FN2_MOUSE_FILE");
    return path && *path;
}

void LoadScript() {
    g_script.loaded = true;
    std::FILE* f = std::fopen(std::getenv("FN2_MOUSE_FILE"), "r");
    if (!f) {
        LOGR("kbm: FN2_MOUSE_FILE could not be opened");
        g_script.done = true;
        return;
    }
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        char op[32] = {};
        if (std::sscanf(line, "%31s", op) != 1 || op[0] == '#') continue;
        Command c;
        c.op = op;
        const char* rest = line + std::strlen(op);
        while (*rest == ' ' || *rest == '\t') rest++;
        if (c.op == "rest") std::sscanf(rest, "%f", &c.ms);
        else if (c.op == "move") std::sscanf(rest, "%f %f %f", &c.a, &c.b, &c.ms);
        else if (c.op == "walk") std::sscanf(rest, "%f %f", &c.a, &c.b);
        else if (c.op == "stick") std::sscanf(rest, "%f %f %f", &c.a, &c.b, &c.ms);
        else if (c.op == "arc" || c.op == "sweep") std::sscanf(rest, "%f %f %f %f", &c.a, &c.b, &c.c, &c.ms);
        else if (c.op == "key") {
            char names[64] = {};
            std::sscanf(rest, "%63s %f", names, &c.ms);
            c.text = names;
        } else if (c.op == "mode" || c.op == "config" || c.op == "char") std::sscanf(rest, "%f", &c.a);
        else if (c.op == "waitvkb") {
        } else if (c.op == "type") {
            c.text = rest;
            while (!c.text.empty() && (c.text.back() == '\n' || c.text.back() == '\r')) c.text.pop_back();
        }
        else if (c.op == "log") {
            c.text = rest;
            while (!c.text.empty() && (c.text.back() == '\n' || c.text.back() == '\r')) c.text.pop_back();
        } else if (c.op == "now") {
            g_script.wait_fight = false;
            continue;
        } else {
            LOGR("kbm: script: unknown command %s", op);
            continue;
        }
        g_script.cmds.push_back(c);
    }
    std::fclose(f);
    LOGR("kbm: script of %d commands", int(g_script.cmds.size()));
}

uint32_t KeyBits(const std::string& names) {
    uint32_t k = 0;
    size_t i = 0;
    while (i <= names.size()) {
        size_t j = names.find('+', i);
        if (j == std::string::npos) j = names.size();
        const std::string n = names.substr(i, j - i);
        if (n == "U") k |= kSkU;
        else if (n == "I") k |= kSkI;
        else if (n == "J") k |= kSkJ;
        else if (n == "K") k |= kSkK;
        else if (n == "M") k |= kSkM;
        else if (n == "COMMA") k |= kSkComma;
        else if (n == "CTRL") k |= kSkCtrl;
        else if (n == "SHIFT") k |= kSkShift;
        i = j + 1;
    }
    return k;
}

// the keys of "key" given by virtual key: RCTRL, N0-N9 (the number pad)
std::vector<uint16_t> KeyVks(const std::string& names) {
    std::vector<uint16_t> v;
    size_t i = 0;
    while (i <= names.size()) {
        size_t j = names.find('+', i);
        if (j == std::string::npos) j = names.size();
        const std::string n = names.substr(i, j - i);
        if (n == "RCTRL") v.push_back(0xA3);
        else if (n == "LCTRL") v.push_back(0xA2);
        else if (n == "SPACE") v.push_back(0x20);
        else if (n.size() == 2 && n[0] == 'N' && n[1] >= '0' && n[1] <= '9') v.push_back(uint16_t(0x60 + (n[1] - '0')));
        i = j + 1;
    }
    return v;
}

// one poll of the script: the counts the mouse moved since the last poll (dx, dy, y up), the keys it holds
void RunScript(float& dx, float& dy) {
    std::lock_guard<std::mutex> hold(g_script_lock);
    Script& s = g_script;
    dx = dy = 0;
    if (!s.loaded) LoadScript();
    if (s.done) return;
    const Clock::time_point now = Clock::now();
    if (!s.started) {
        if (s.wait_fight) {  // the fight's input step has run for a second (50 steps)
            static uint32_t first = 0;
            const uint32_t steps = FightInputSteps();
            if (!steps) return;
            if (!first) first = steps;
            if (steps - first < 50) return;
        }
        s.started = true;
        s.cmd_start = now;
        s.sent_x = s.sent_y = 0;
        LOGR("kbm: script starts");
    }
    while (s.at < s.cmds.size()) {
        const Command& c = s.cmds[s.at];
        const float t = Ms(now - s.cmd_start);
        const float f = c.ms > 0 ? std::min(t / c.ms, 1.0f) : 1.0f;
        bool finished = t >= c.ms;
        s.keys = 0;
        s.vks.clear();
        s.stick = false;
        if (c.op == "walk") {
            s.walk_x = c.a, s.walk_y = c.b;
            finished = true;
        } else if (c.op == "stick") {
            s.stick = !finished, s.stick_x = c.a, s.stick_y = c.b;
        } else if (c.op == "move") {
            dx += c.a * f - s.sent_x, dy += c.b * f - s.sent_y;
            s.sent_x = c.a * f, s.sent_y = c.b * f;
        } else if (c.op == "arc") {
            constexpr float kRad = 3.14159265f / 180.0f;
            const float a0 = c.a * kRad, a = (c.a + (c.b - c.a) * f) * kRad;
            const float x = c.c * (std::cos(a) - std::cos(a0)), y = c.c * (std::sin(a) - std::sin(a0));
            dx += x - s.sent_x, dy += y - s.sent_y;
            s.sent_x = x, s.sent_y = y;
        } else if (c.op == "sweep") {
            // the distance so far along a path whose direction turns from a to b at speed c
            constexpr float kRad = 3.14159265f / 180.0f;
            const float total = c.c * c.ms / 1000.0f, turn = (c.b - c.a) * kRad;
            float x, y;
            if (std::fabs(turn) < 1e-4f) {
                x = total * f * std::cos(c.a * kRad), y = total * f * std::sin(c.a * kRad);
            } else {
                const float r = total / turn, a0 = c.a * kRad, a = a0 + turn * f;
                x = r * (std::sin(a) - std::sin(a0)), y = -r * (std::cos(a) - std::cos(a0));
            }
            dx += x - s.sent_x, dy += y - s.sent_y;
            s.sent_x = x, s.sent_y = y;
        } else if (c.op == "key") {
            if (!finished) s.keys = KeyBits(c.text), s.vks = KeyVks(c.text);
        } else if (c.op == "mode") {
            mouse_punch = uint32_t(c.a) ? 1 : 0;
            LOGR("kbm: script: mouse punching %s", mouse_punch ? "stick position" : "stick speed");
            finished = true;
        } else if (c.op == "config") {
            SetControllerConfig(0, int(c.a) - 1);
            LOGR("kbm: script: controller 1 on CONFIG %d (reads %d)", int(c.a), ControllerConfig(0) + 1);
            finished = true;
        } else if (c.op == "log") {
            LOGR("kbm: script: %s", c.text.c_str());
            finished = true;
        } else if (c.op == "waitvkb") {
            finished = KeyboardTypingOpen();
        } else if (c.op == "type") {
            for (char ch : c.text) TypingInject(uint8_t(ch));
            LOGR("kbm: script: typed \"%s\"", c.text.c_str());
            finished = true;
        } else if (c.op == "char") {
            TypingInject(uint8_t(c.a));
            finished = true;
        }
        if (!finished) return;
        s.at++;
        s.cmd_start = now;
        s.sent_x = s.sent_y = 0;
    }
    if (!s.done) {
        s.done = true;
        s.keys = 0;
        s.vks.clear();
        s.stick = false;
        s.walk_x = s.walk_y = 0;
        LOGR("kbm: script done");
    }
}

// the mouse since the last poll in counts (y up; sensitivity and invert applied) and the poll's interval (s). Taken on
// the game thread (controller 1's poll) and, out of a fight, the render thread (HoverMouse): one at a time.
std::mutex g_mouse_lock;
bool MouseCounts(float& cx, float& cy, float& dt) {
    std::lock_guard<std::mutex> hold(g_mouse_lock);
    static Clock::time_point last = Clock::now();
    const Clock::time_point now = Clock::now();
    dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.001f, 0.1f);
    last = now;
    if (ScriptOn()) {
        RunScript(cx, cy);
        const float k = app::Get().mouse_sensitivity / 100.0f;
        cx *= k, cy *= k;
        return true;
    }
    float rx = 0, ry = 0;
    if (!input::TakeMouse(rx, ry)) return false;
    cx = rx * kFullRate * dt, cy = ry * kFullRate * dt;  // TakeMouse's rate times its own interval (about this one)
    return true;
}

void AddStick(input::Pad& pad, float x, float y) {
    auto add = [](int16_t& a, float v) { a = int16_t(std::clamp(a + v * 32767.0f, -32767.0f, 32767.0f)); };
    add(pad.rx, x);
    add(pad.ry, y);
}

// --- the mouse as the stick's position ----------------------------------------------------------------------------
constexpr float kCountsFull = 360.0f;  // mouse counts from the middle to the rim at 100% sensitivity
constexpr float kRestMs = 70.0f;       // the mouse still this long: the stick springs back
constexpr float kReturnMs = 30.0f;     // ...over about this long
constexpr float kInner = 0.12f;        // a point this near the middle reads as the middle

struct PositionState {
    float x = 0, y = 0;  // -1 to 1, y up
    Clock::time_point last_move = Clock::now();
};
PositionState g_pos;

// hold: a block key is held (BlockHeld): the stick stays where the mouse put it, so a guard lasts while the block does
void PositionStick(input::Pad& pad, bool have, float cx, float cy, float dt, bool hold) {
    const Clock::time_point now = Clock::now();
    if (!have) {
        g_pos = {};
        return;
    }
    if (cx != 0 || cy != 0) {
        g_pos.x += cx / kCountsFull;
        g_pos.y += cy / kCountsFull;
        const float m = std::hypot(g_pos.x, g_pos.y);
        if (m > 1) g_pos.x /= m, g_pos.y /= m;  // past the rim: slide round it
        g_pos.last_move = now;
    } else if (!hold && Ms(now - g_pos.last_move) > kRestMs) {
        const float f = std::exp(-dt * 1000.0f / (kReturnMs / 3));
        g_pos.x *= f, g_pos.y *= f;
        if (std::hypot(g_pos.x, g_pos.y) < 0.02f) g_pos.x = g_pos.y = 0;
    }
    float x = g_pos.x, y = g_pos.y;
    if (std::hypot(x, y) < kInner) x = y = 0;
    AddStick(pad, x, y);
}

// --- the mouse's speed as the stick's push ---------------------------------------------------------------------------
// The push follows the speed (0.2 + 0.8 * rate, the SDK's MouseStick: a slow move still clears the game's stick dead
// zone) and points along the motion (its direction smoothed over about a frame). While a stroke goes on the push never
// drops faster than kHoldFade a second, so the slow middle of a roll keeps the stick out at the rim; the stroke ends,
// and the stick goes back to the middle, once the mouse has been still for kStopMs. A stroke that has gone kStrokeCounts
// pushes at least kStrokePush however slowly it goes (the game takes a push past about 0.7 as a punch's motion), so a
// slow, deliberate stroke is a punch too, where the old way only a quick one was.
constexpr float kDeadZone = 0.2f, kSmoothMs = 16.0f, kHoldFade = 1.5f, kStopMs = 45.0f;
constexpr float kStrokeCounts = 90.0f, kStrokePush = 0.85f;
struct SpeedState {
    float dx = 0, dy = 0;  // the motion's direction, smoothed
    float push = 0;        // 0 to 1
    float travel = 0;      // counts the stroke has gone
    Clock::time_point last_move = Clock::now();
};
SpeedState g_speed;

void SpeedStick(input::Pad& pad, bool have, float cx, float cy, float dt, bool hold) {
    const Clock::time_point now = Clock::now();
    if (!have) {
        g_speed = {};
        return;
    }
    if (cx != 0 || cy != 0) {
        const float rate = std::hypot(cx, cy) / (kFullRate * dt);
        const float f = std::min(1.0f, dt * 1000.0f / kSmoothMs);
        const float m = std::hypot(cx, cy);
        g_speed.dx += (cx / m - g_speed.dx) * f;
        g_speed.dy += (cy / m - g_speed.dy) * f;
        g_speed.travel += m;
        float want = kDeadZone + (1 - kDeadZone) * std::min(rate, 1.0f);
        if (g_speed.travel >= kStrokeCounts) want = std::max(want, kStrokePush);
        // the push rises at once with the speed and, while the mouse keeps moving, falls slowly
        g_speed.push = std::max(want, g_speed.push - kHoldFade * dt);
        g_speed.last_move = now;
    } else if (!hold && Ms(now - g_speed.last_move) > kStopMs) {
        g_speed.push = 0;
        g_speed.travel = 0;
        g_speed.dx = g_speed.dy = 0;
    }
    const float d = std::hypot(g_speed.dx, g_speed.dy);
    if (g_speed.push <= 0 || d < 1e-3f) return;
    AddStick(pad, g_speed.dx / d * g_speed.push, g_speed.dy / d * g_speed.push);
}

// --- punch keys -------------------------------------------------------------------------------------------------
constexpr float kD = 0.7071f;     // a diagonal at full throw
constexpr float kStepMs = 20.0f;  // one of the game's steps (50 a second)
constexpr int kButtonSteps = 3;   // a button punch held at least this many steps (two buttons together for uppercuts)

struct Point {
    float x, y;
    int steps;  // how many steps the stick holds it
};
// The stick paths of Total Punch Control, from the game's punch table (0x2D4B30; FINDINGS.md "Controls"): a straight
// is the stick pushed up-left or up-right; a hook pushed to the side and rolled up; an uppercut pushed down to the side
// and rolled up through the side. Checked with FN2_MOUSE_FILE and FN2_INPUT_TRACE (PROGRESS.md 2026-12-12).
enum Punch { kLeftJab, kRightJab, kLeftHook, kRightHook, kLeftUpper, kRightUpper, kPunches };
using Path = std::array<Point, 7>;  // steps 0 ends it
constexpr Path kPaths[kPunches] = {
    {{{-kD, kD, 3}}},
    {{{kD, kD, 3}}},
    {{{-1, 0, 2}, {-0.92f, 0.38f, 1}, {-kD, kD, 1}, {-0.38f, 0.92f, 2}}},
    {{{1, 0, 2}, {0.92f, 0.38f, 1}, {kD, kD, 1}, {0.38f, 0.92f, 2}}},
    {{{0, -1, 2}, {-kD, -kD, 1}, {-1, 0, 1}, {-kD, kD, 1}, {0, 1, 2}}},
    {{{0, -1, 2}, {kD, -kD, 1}, {1, 0, 1}, {kD, kD, 1}, {0, 1, 2}}},
};
// Space: the haymaker, a fully wound-up hook or uppercut ("fully wind up your hooks and uppercuts", xloc_gm 12514; the
// owner: a direction, down, and up). The recognizer (0x124BB) keeps a wind-up in the input slot's +0x6C (a float, 0
// to 1): how far the stick has gone back from where it came into the punch's zone (the punch table 0x2D4B30: +0x10,
// 0x200 = 45 degrees, is full), away from the punch's roll. So the stick comes into the punch's zone, goes back down
// past it, and rolls up from there: the left hook from the left down to straight down and back up over the left (the
// slot trace: wind-up 1.0 as the hook goes, against 0 for the old path from the far side, which came into the zone
// from below); an uppercut from its low side past straight down and back up its own side (the left one from just left of
// straight down: from down-left the game throws it at once, unwound). Straights have none.
constexpr Path kHaymakers[kPunches] = {
    {{{-kD, kD, 3}}},
    {{{kD, kD, 3}}},
    {{{-1, 0, 4}, {-kD, -kD, 2}, {0, -1, 4}, {-kD, -kD, 1}, {-1, 0, 1}, {-kD, kD, 1}, {-0.38f, 0.92f, 2}}},
    {{{1, 0, 4}, {kD, -kD, 2}, {0, -1, 4}, {kD, -kD, 1}, {1, 0, 1}, {kD, kD, 1}, {0.38f, 0.92f, 2}}},
    {{{-0.38f, -0.92f, 4}, {kD, -kD, 4}, {0, -1, 1}, {-kD, -kD, 1}, {-1, 0, 1}, {-kD, kD, 1}, {0, 1, 2}}},
    {{{kD, -kD, 4}, {-0.38f, -0.92f, 4}, {0, -1, 1}, {kD, -kD, 1}, {1, 0, 1}, {kD, kD, 1}, {0, 1, 2}}},
};
// the letters as the number pad (NevEd 2026-12-25): U I O, J K L and M comma period are its rows 7 8 9, 4 5 6 and
// 1 2 3, so U O straights, J L hooks, M period uppercuts, and with a block key held U I O and J K L aim the guard
constexpr uint16_t kKeys[kPunches] = {'U', 'O', 'J', 'L', 'M', 0xBE /* VK_OEM_PERIOD */};
constexpr uint32_t kScriptKeys[kPunches] = {kSkU, kSkI, kSkJ, kSkK, kSkM, kSkComma};
// the number pad as well (NumLock on), in rows of three: 7 9 straights, 4 6 hooks, 1 3 uppercuts
constexpr uint16_t kPadKeys[kPunches] = {0x67, 0x69, 0x64, 0x66, 0x61, 0x63};
constexpr uint16_t kSpace = 0x20;      // Space: the haymaker (the left thumb rests on it; left Ctrl was, before)
constexpr uint16_t kBlockKeys[] = {0xA3, 0xA2, 0xA1};  // VK_RCONTROL, VK_LCONTROL, VK_RSHIFT: block, aimed with the
                                                       // number pad or the letters (right Shift for a Mac's one Ctrl)
// Right Ctrl held blocks: on CONFIG 1-4 it holds RT (block) with the right stick pointed by the number pad's top
// row 7 8 9 (up-left, up, up-right) or its middle row 4 5 6 (down-left, down, down-right): straight up and down guard
// the head and the body, the diagonals parry. CONFIG 5 and 6 block with the right stick alone (RT punches there), so
// there only the stick moves, up when no direction is held.
struct BlockDir {
    uint16_t vk;
    float x, y;
};
constexpr BlockDir kBlockDirs[] = {{0x67, -kD, kD}, {0x68, 0, 1},   {0x69, kD, kD},
                                   {0x64, -kD, -kD}, {0x65, 0, -1}, {0x66, kD, -kD},
                                   {'U', -kD, kD},   {'I', 0, 1},   {'O', kD, kD},
                                   {'J', -kD, -kD},  {'K', 0, -1},  {'L', kD, -kD}};
// the face buttons of a button configuration: X left straight, Y right straight, A left hook, B right hook, X+A the
// left uppercut, Y+B the right (0x113E0 turns X Y A B into 0x02 0x04 0x08 0x10; 0x11C00 makes 0x20 of 0x02|0x08 and
// 0x40 of 0x04|0x10)
constexpr uint8_t kButtonsOf[kPunches] = {
    1u << (input::kX - input::kA), 1u << (input::kY - input::kA), 1u << (input::kA - input::kA),
    1u << (input::kB - input::kA), (1u << (input::kX - input::kA)) | (1u << (input::kA - input::kA)),
    (1u << (input::kY - input::kA)) | (1u << (input::kB - input::kA))};

struct Playing {
    const Path* path = nullptr;  // a stick motion
    uint8_t buttons = 0;         // or face buttons (analog bits, A = 1)
    bool hold_rt = false;        // RT held through it (CONFIG 5 and 6's "PUNCH")
    int key = -1;                // the punch key that started it
};
std::mutex g_lock;
Playing g_playing, g_queued;
Clock::time_point g_started;
std::array<bool, kPunches> g_down{};
bool g_resting = false;
Clock::time_point g_rest_start;

// The comma as window messages too (PunchKeyMessage): on the owner's PC comma types (Notepad) but GetAsyncKeyState never
// reports VK_OEM_COMMA (2026-12-12), as with a key sent as a character (VK_PACKET) by keyboard software. A WM_KEYDOWN
// of 0xBC holds it until its WM_KEYUP; a WM_CHAR ',' alone holds it for kCharHoldMs (a typed repeat keeps it held).
constexpr int64_t kCharHoldMs = 120;
std::atomic<bool> g_comma_key{false};
std::atomic<int64_t> g_comma_until{0};
std::atomic<bool> g_period_key{false};  // the period, an uppercut key since 2026-12-25, held the same way
std::atomic<int64_t> g_period_until{0};
int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

bool Down(uint16_t vk) {
    if (!vk) return false;
    if (vk == 0xBC && (g_comma_key || NowMs() < g_comma_until)) return true;
    if (vk == 0xBE && (g_period_key || NowMs() < g_period_until)) return true;
    if (ScriptOn()) {
        std::lock_guard<std::mutex> hold(g_script_lock);
        for (uint16_t k : g_script.vks)
            if (k == vk) return true;
    }
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

// a key bound to some console control in the settings window is left to that binding; the right stick's old default
// keys (I K J L, before the punch keys) do not count, as a settings file saved back then still names them
bool BoundElsewhere(uint16_t vk) {
    static const std::pair<int, uint16_t> kOldDefaults[] = {
        {input::kRSUp, 'I'}, {input::kRSDown, 'K'}, {input::kRSLeft, 'J'}, {input::kRSRight, 'L'}};
    for (int c = 0; c < input::kControls; c++)
        for (uint16_t k : input::ControlKeys(c)) {
            if (k != vk) continue;
            bool old = false;
            for (const auto& [oc, ok] : kOldDefaults)
                if (oc == c && ok == k) old = true;
            if (!old) return true;
        }
    return false;
}

Playing Start(int p, bool ctrl, int config) {
    Playing pl;
    pl.key = p;
    if (config >= 2 && !ctrl) {
        pl.buttons = kButtonsOf[p];
    } else {
        pl.path = ctrl ? &kHaymakers[p] : &kPaths[p];
        pl.hold_rt = config >= 4;
    }
    return pl;
}

void PunchKeys(input::Pad& pad) {
    const app::Settings& s = app::Get();
    const void* hwnd = app::Window();
    const bool script = ScriptOn();
    const bool keys_live = punch_keys && !KeyboardTypingOpen() && (script || InFight()) &&
                           (script || (s.keyboard && hwnd && GetForegroundWindow() == hwnd && !app::OverlayOpen()));
    uint32_t sk = 0;
    if (script) {
        std::lock_guard<std::mutex> hold(g_script_lock);
        sk = g_script.keys;
    }
    std::lock_guard<std::mutex> hold(g_lock);
    const Clock::time_point now = Clock::now();
    const int config = ControllerConfig(0);
    bool block = false;
    for (uint16_t k : kBlockKeys) block = block || (Down(k) && !BoundElsewhere(k));
    if (keys_live && block) {
        g_playing = g_queued = {};
        g_resting = false;
        g_down.fill(true);  // a punch key held on letting go does not throw
        float x = 0, y = 0;
        for (const BlockDir& b : kBlockDirs)
            if (Down(b.vk)) x = b.x, y = b.y;
        // or the arrows (laptops without a number pad): up the head, down the body, with left or right the parries;
        // the d-pad they play is let go meanwhile
        const float ax = float(Down(0x27)) - float(Down(0x25)), ay = float(Down(0x26)) - float(Down(0x28));
        if (ax != 0 || ay != 0) {
            const float m = std::hypot(ax, ay);
            x = ax / m, y = ay / m;
        }
        pad.buttons &= uint16_t(~((1u << input::kUp) | (1u << input::kDown) | (1u << input::kLeft) | (1u << input::kRight)));
        if (config >= 4 && x == 0 && y == 0) y = 1;
        if (config < 4) pad.analog[input::kRT - input::kA] = 255;
        if (x != 0 || y != 0) {
            pad.rx = int16_t(std::lround(x * 32767.0f));
            pad.ry = int16_t(std::lround(y * 32767.0f));
        }
        return;
    }
    if (keys_live) {
        const bool ctrl = (sk & kSkCtrl) || (Down(kSpace) && !BoundElsewhere(kSpace));
        for (int p = 0; p < kPunches; p++) {
            const bool d = (sk & kScriptKeys[p]) || (Down(kKeys[p]) && !BoundElsewhere(kKeys[p])) ||
                           (Down(kPadKeys[p]) && !BoundElsewhere(kPadKeys[p]));
            if (d && !g_down[p]) {
                const Playing pl = Start(p, ctrl, config);
                if (!g_playing.path && !g_playing.buttons) g_playing = pl, g_started = now;
                else g_queued = pl;
            }
            g_down[p] = d;
        }
        if (sk & kSkShift) pad.analog[input::kLT - input::kA] = 255;  // the script's Shift (LT, as default_keys)
    } else {
        g_down = {};
        g_queued = {};
    }
    while (g_playing.path || g_playing.buttons) {
        const float at_all = Ms(now - g_started) / kStepMs;
        if (!g_resting) {
            if (g_playing.buttons) {
                // held for kButtonSteps, and on while the key stays down
                if (at_all < kButtonSteps || (g_playing.key >= 0 && g_down[size_t(g_playing.key)])) {
                    for (int b = 0; b < 8; b++)
                        if (g_playing.buttons & (1u << b)) pad.analog[b] = 255;
                    return;
                }
            } else {
                float at = at_all;
                const Point* point = nullptr;
                for (const Point& pt : *g_playing.path) {
                    if (!pt.steps) break;
                    if (at < pt.steps) {
                        point = &pt;
                        break;
                    }
                    at -= pt.steps;
                }
                if (point) {
                    if (g_playing.hold_rt) pad.analog[input::kRT - input::kA] = 255;
                    pad.rx = int16_t(std::lround(point->x * 32767.0f));
                    pad.ry = int16_t(std::lround(point->y * 32767.0f));
                    return;
                }
            }
            g_resting = true;  // done: one step at rest (the game sees the stick or buttons let go), then the next
            g_rest_start = now;
        }
        if (Ms(now - g_rest_start) < kStepMs) {
            if (g_playing.path) pad.rx = pad.ry = 0;
            return;
        }
        g_resting = false;
        g_playing = g_queued, g_queued = {}, g_started = now;
    }
}
// a block key held: either Ctrl, or (CONFIG 1-4, where RT blocks) a key or mouse button bound to RT
bool BlockHeld(int config) {
    for (uint16_t k : kBlockKeys)
        if (Down(k) && !BoundElsewhere(k)) return true;
    if (config >= 0 && config < 4)
        for (uint16_t k : input::ControlKeys(input::kRT))
            if (Down(k)) return true;
    return false;
}

// Out of a fight only the menus' keys play controller 1: Enter and Backspace (A and B), the arrows, Escape, Tab and
// Page Up and Down (the page keys, below),
// the mouse's buttons, T (X, which some screens use) and H, the menus' Help key (Y; C, Y in a fight, is the clinch).
// The fight's keys (F G, E R, C, Z V, P, W A S D, Shift) are let go there, as the punch keys are (PunchKeys); a
// controller's own buttons are left alone.
bool MenuKey(uint16_t k) {
    switch (k) {
        case 0x01: case 0x02: case 0x04:              // the mouse's buttons
        case 0x08: case 0x09: case 0x0D: case 0x1B:   // Backspace, Tab, Enter, Escape
        case 0x25: case 0x26: case 0x27: case 0x28:   // the arrows
        case 'T':
            return true;
        default:
            return false;
    }
}

void MenuKeysOnly(input::Pad& pad) {
    const void* hwnd = app::Window();
    if (!app::Get().keyboard || InFight() || !hwnd || GetForegroundWindow() != hwnd) return;
    const uint32_t physical = input::HeldControls();
    for (int c = 0; c < input::kControls; c++) {
        if (physical & (1u << c)) continue;
        bool fight = false, menu = false;
        for (uint16_t k : input::ControlKeys(c)) {
            if (!k || !(GetAsyncKeyState(k) & 0x8000)) continue;
            (MenuKey(k) ? menu : fight) = true;
        }
        if (!fight || menu) continue;
        if (c < input::kA) pad.buttons &= uint16_t(~(1u << c));
        else if (c <= input::kRT) pad.analog[c - input::kA] = 0;
        else if (c == input::kLSLeft || c == input::kLSRight) pad.lx = 0;
        else if (c == input::kLSUp || c == input::kLSDown) pad.ly = 0;
        else if (c == input::kRSLeft || c == input::kRSRight) pad.rx = 0;
        else pad.ry = 0;
    }
    if (GetAsyncKeyState(kMenuHelpKey) & 0x8000) pad.analog[input::kY - input::kA] = 255;
    // the menus' page keys (NevEd 2026-12-25): Page Down or Tab is RT, Page Up or Shift+Tab LT, which turn the pages of
    // Create Champ and the other screens with pages (the triggers have no key there but Shift and the right mouse
    // button). Tab is the Back button no more out of a fight; not while the keyboard types into a field
    if (KeyboardTypingOpen()) return;
    const bool tab = GetAsyncKeyState(0x09) & 0x8000, shift = GetAsyncKeyState(0x10) & 0x8000;
    if (tab && !(physical & (1u << input::kBack))) pad.buttons &= uint16_t(~(1u << input::kBack));
    if ((GetAsyncKeyState(0x22) & 0x8000) || (tab && !shift)) pad.analog[input::kRT - input::kA] = 255;
    if ((GetAsyncKeyState(0x21) & 0x8000) || (tab && shift)) pad.analog[input::kLT - input::kA] = 255;
}
}  // namespace

// Key trace (on in test builds while keyboard play is tuned; FN2_KEY_TRACE=0 off): each change of the keys that move,
// lean, punch and block (W A S D, the Shifts, U I J K M comma, the Ctrls, the number pad, as the system reports them) and of what controller 1 makes of them (LT, the
// left stick), with the time, so a key that flickers while held shows which side flickers.
void KeyTrace(const input::Pad& pad) {
    static const bool on = [] {
        const char* e = std::getenv("FN2_KEY_TRACE");
        return !(e && *e == '0');
    }();
    if (!on) return;
    static std::mutex lock;
    static uint32_t last_keys = 0xFFFFFFFF, last_lt = 0xFFFF;
    static int last_lx = 1 << 20, last_ly = 1 << 20;
    static int lines = 0;
    constexpr uint16_t kVks[] = {'W',  'A',  'S',  'D',  0x10, 0xA0, 0xA1, 'U',  'I',  'J',  'K',  'M',  0xBC,
                                 0xA2, 0xA3, 0x61, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x90};
    constexpr const char* kNames[] = {"W",     "A",     "S",     "D",  "Shift", "LShift", "RShift", "U",
                                      "I",     "J",     "K",     "M",  "Comma", "LCtrl",  "RCtrl",  "Num1",
                                      "Num3",  "Num4",  "Num5",  "Num6", "Num7", "Num8",  "Num9",   "NumLock"};
    uint32_t keys = 0;
    for (size_t i = 0; i < std::size(kVks); i++)
        if (GetAsyncKeyState(kVks[i]) & 0x8000) keys |= 1u << i;
    const uint32_t lt = pad.analog[input::kLT - input::kA];
    std::lock_guard<std::mutex> hold(lock);
    if (keys == last_keys && lt == last_lt && pad.lx == last_lx && pad.ly == last_ly) return;
    last_keys = keys, last_lt = lt, last_lx = pad.lx, last_ly = pad.ly;
    if (lines >= 4000) return;
    lines++;
    std::string down;
    for (size_t i = 0; i < std::size(kVks); i++)
        if (keys & (1u << i)) down += std::string(down.empty() ? "" : "+") + kNames[i];
    LOGR("kbm: keys [%s] pad LT %u stick %d %d", down.c_str(), lt, int(pad.lx), int(pad.ly));
}

bool HoverMove(float cx, float cy);  // src/game/menu_hover.cpp
void HoverPad(input::Pad& pad);

// the render thread, each frame drawn out of a fight: the menus' pointer follows the mouse at the frame rate, not only
// at the game's polls (which come unevenly in the menus, so a pointer moved only there jumps)
void HoverMouse() {
    if (ScriptOn() || InFight()) return;
    float cx = 0, cy = 0, dt = 0;
    if (MouseCounts(cx, cy, dt)) HoverMove(cx, cy);
}

// Enter held, with the game's window in front and the keyboard on (test_pad.cpp: Enter is START on the title)
bool EnterKeyDown() {
    const void* hwnd = app::Window();
    return app::Get().keyboard && hwnd && GetForegroundWindow() == hwnd && (GetAsyncKeyState(0x0D) & 0x8000);
}

// controller 1's poll (test_pad.cpp), before netplay takes it
void KeyboardMousePad(input::Pad& pad) {
    KeyTrace(pad);
    MenuKeysOnly(pad);
    float cx = 0, cy = 0, dt = 0.016f;
    bool have = MouseCounts(cx, cy, dt);
    if (ScriptOn()) pad.connected = true;
    if (have && HoverMove(cx, cy)) have = false, cx = cy = 0;  // out of a fight: the menus' pointer (menu_hover.cpp)
    HoverPad(pad);
    const bool hold = InFight() && BlockHeld(ControllerConfig(0));  // the guard stays put while blocking
    if (mouse_punch == 1) PositionStick(pad, have, cx, cy, dt, hold);
    else SpeedStick(pad, have, cx, cy, dt, hold);
    PunchKeys(pad);
    if (ScriptOn()) {
        std::lock_guard<std::mutex> hold(g_script_lock);
        if (g_script.walk_x || g_script.walk_y) {
            pad.lx = int16_t(std::lround(std::clamp(g_script.walk_x, -1.0f, 1.0f) * 32767.0f));
            pad.ly = int16_t(std::lround(std::clamp(g_script.walk_y, -1.0f, 1.0f) * 32767.0f));
        }
        if (g_script.stick) {
            pad.rx = int16_t(std::lround(std::clamp(g_script.stick_x, -1.0f, 1.0f) * 32767.0f));
            pad.ry = int16_t(std::lround(std::clamp(g_script.stick_y, -1.0f, 1.0f) * 32767.0f));
        }
    }
}

// the window's key messages (game_info.cpp's WindowMessage), never taken: the comma held by message as well as by key
// state (Down); each comma message logged (first 200) while that is looked into
bool PunchKeyMessage(uint32_t msg, uintptr_t wp, intptr_t lp) {
    constexpr uint32_t kKeyDown = 0x100, kKeyUp = 0x101, kChar = 0x102, kSysKeyDown = 0x104, kSysKeyUp = 0x105;
    constexpr uintptr_t kComma = 0xBC, kPacket = 0xE7;
    bool comma = false;
    if ((msg == kKeyDown || msg == kSysKeyDown) && wp == kComma) g_comma_key = true, comma = true;
    else if ((msg == kKeyUp || msg == kSysKeyUp) && wp == kComma) g_comma_key = false, comma = true;
    else if (msg == kChar && wp == ',') g_comma_until = NowMs() + kCharHoldMs, comma = true;
    else if ((msg == kKeyDown || msg == kSysKeyDown) && wp == 0xBE) g_period_key = true;
    else if ((msg == kKeyUp || msg == kSysKeyUp) && wp == 0xBE) g_period_key = false;
    else if (msg == kChar && wp == '.') g_period_until = NowMs() + kCharHoldMs;
    else if ((msg == kKeyDown || msg == kKeyUp) && wp == kPacket) comma = true;
    static std::atomic<int> told{0};
    if (comma && told++ < 200)
        LOGR("kbm: window message %03X key %02X (scan %02X) async comma %d", unsigned(msg), unsigned(wp),
             unsigned((lp >> 16) & 0xFF), (GetAsyncKeyState(0xBC) & 0x8000) ? 1 : 0);
    return false;
}

}  // namespace fn2
