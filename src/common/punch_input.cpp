// Keyboard and mouse punching (Total Punch Control) for controller 1.
//
// The mouse in a fight (GameInfo::mouse_direct: the runtime leaves the mouse to this file). Two ways, by the
// mouse_punch setting:
//   0 "Stick speed": the SDK's own mouse look, as before: how fast the mouse moves is how far the stick is pushed.
//   1 "Stick position" (default, made for trackpads): the mouse moves a point on the stick's face. A stroke up-left is
//     the stick pushed up-left and held there while the finger rests; sweeping round from the left to the top is the
//     stick rolled round its rim, as Total Punch Control's hooks and uppercuts ask. When the mouse stops for kRestMs the
//     stick springs back to the middle, so a punch is one stroke and a pause. Strokes past the rim slide along it.
//
// Punch keys play a punch's whole stick motion for you, the stick path the game reads as that punch (kPaths), so every
// punch is one key: U and I the left and right jab (straight), J and K the left and right hook, M and comma the left and
// right uppercut. Held with Ctrl, the haymaker of that punch (the pull back first). Held with Shift (LT, lean), to the
// body, as on the pad. A path plays out over a few of the game's 50 a second steps; a key pressed meanwhile waits for
// it, one at most.
//
// Netplay: all of this becomes controller 1's report before net::NetPad, so the other copy is sent the stick as it came
// out, not the mouse or the keys: both copies see the same input.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>  // the Mac build's is platform/sdl/windows.h (GetAsyncKeyState through SDL)

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"

namespace fn2 {

uint32_t mouse_punch = 1;           // the setting: 0 stick speed (the old way), 1 stick position
bool punch_keys = true;             // the setting: the punch keys play punches
bool KeyboardTypingOpen();          // src/game/typing.cpp: the on-screen keyboard takes the keys

namespace {
using Clock = std::chrono::steady_clock;

// --- the mouse as the stick's position ---------------------------------------------------------------------------
constexpr float kCountsFull = 360.0f;  // mouse counts from the middle to the rim at 100% sensitivity
constexpr float kRestMs = 70.0f;       // the mouse still this long: the stick springs back
constexpr float kReturnMs = 30.0f;     // ...over about this long
constexpr float kInner = 0.12f;        // a point this near the middle reads as the middle

struct MouseStickState {
    float x = 0, y = 0;  // -1 to 1, y up
    Clock::time_point last_move = Clock::now(), last_poll = Clock::now();
};
MouseStickState g_ms;

// TakeMouse gives the movement as a rate (full deflections a second at 2400 counts a second); times the time since its
// last call, the counts moved (scaled by the sensitivity setting)
void PositionStick(input::Pad& pad) {
    float rx = 0, ry = 0;
    const Clock::time_point now = Clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(now - g_ms.last_poll).count(), 0.001f, 0.1f);
    g_ms.last_poll = now;
    if (!input::TakeMouse(rx, ry)) {
        g_ms = {};
        return;
    }
    const float counts_x = rx * 2400.0f * dt, counts_y = ry * 2400.0f * dt;  // sensitivity and invert applied
    if (counts_x != 0 || counts_y != 0) {
        g_ms.x += counts_x / kCountsFull;
        g_ms.y += counts_y / kCountsFull;
        const float m = std::hypot(g_ms.x, g_ms.y);
        if (m > 1) g_ms.x /= m, g_ms.y /= m;  // past the rim: slide round it
        g_ms.last_move = now;
    } else if (std::chrono::duration<float, std::milli>(now - g_ms.last_move).count() > kRestMs) {
        const float f = std::exp(-dt * 1000.0f / (kReturnMs / 3));
        g_ms.x *= f, g_ms.y *= f;
        if (std::hypot(g_ms.x, g_ms.y) < 0.02f) g_ms.x = g_ms.y = 0;
    }
    float x = g_ms.x, y = g_ms.y;
    if (std::hypot(x, y) < kInner) x = y = 0;
    auto add = [](int16_t& a, float v) { a = int16_t(std::clamp(a + v * 32767.0f, -32767.0f, 32767.0f)); };
    add(pad.rx, x);
    add(pad.ry, y);
}

// the old way: the movement's speed (the SDK's MouseStick, which mouse_direct turns off)
void SpeedStick(input::Pad& pad) {
    float rx = 0, ry = 0;
    if (!input::TakeMouse(rx, ry)) return;
    static float sx = 0, sy = 0;
    auto deflect = [](float v) {
        if (v == 0) return 0.0f;
        return std::copysign(0.2f + 0.8f * std::min(std::fabs(v), 1.0f), v);
    };
    sx += (deflect(rx) - sx) * 0.9f;
    sy += (deflect(ry) - sy) * 0.9f;
    if (std::fabs(sx) < 0.01f) sx = 0;
    if (std::fabs(sy) < 0.01f) sy = 0;
    pad.rx = int16_t(std::clamp(pad.rx + sx * 32767.0f, -32767.0f, 32767.0f));
    pad.ry = int16_t(std::clamp(pad.ry + sy * 32767.0f, -32767.0f, 32767.0f));
}

// --- punch keys -------------------------------------------------------------------------------------------------
constexpr float kD = 0.7071f;  // a diagonal at full throw
constexpr float kStepMs = 20.0f;  // one of the game's steps (50 a second)

struct Point {
    float x, y;
    int steps;  // how many steps the stick holds it
};
// The stick paths, from the game's controls (Total Punch Control): a straight is the stick pushed up-left or up-right;
// a hook is pushed left (right) and rolled up; an uppercut pushed down, rolled through left (right), then up. A
// haymaker pulls back first: the hook's from the side down and back up, the uppercut's held low first. To be tuned by
// play: each is the least the game takes as that punch, read off FN2_PAD_FILE runs and the screen reader's cues.
enum Punch { kLeftJab, kRightJab, kLeftHook, kRightHook, kLeftUpper, kRightUpper, kPunches };
using Path = std::array<Point, 6>;  // steps 0 ends it
const Path kPaths[kPunches] = {
    {{{-kD, kD, 3}}},
    {{{kD, kD, 3}}},
    {{{-1, 0, 2}, {-0.92f, 0.38f, 1}, {-kD, kD, 1}, {-0.38f, 0.92f, 2}}},
    {{{1, 0, 2}, {0.92f, 0.38f, 1}, {kD, kD, 1}, {0.38f, 0.92f, 2}}},
    {{{0, -1, 2}, {-kD, -kD, 1}, {-1, 0, 1}, {-kD, kD, 1}, {0, 1, 2}}},
    {{{0, -1, 2}, {kD, -kD, 1}, {1, 0, 1}, {kD, kD, 1}, {0, 1, 2}}},
};
const Path kHaymakers[kPunches] = {
    {{{0, -1, 3}, {-kD, kD, 3}}},  // a straight's pull back: down, then the jab
    {{{0, -1, 3}, {kD, kD, 3}}},
    {{{-1, 0, 2}, {-kD, -kD, 2}, {-1, 0, 1}, {-kD, kD, 1}, {-0.38f, 0.92f, 2}}},
    {{{1, 0, 2}, {kD, -kD, 2}, {1, 0, 1}, {kD, kD, 1}, {0.38f, 0.92f, 2}}},
    {{{0, -1, 4}, {-kD, -kD, 1}, {-1, 0, 1}, {-kD, kD, 1}, {0, 1, 2}}},
    {{{0, -1, 4}, {kD, -kD, 1}, {1, 0, 1}, {kD, kD, 1}, {0, 1, 2}}},
};
constexpr uint16_t kKeys[kPunches] = {'U', 'I', 'J', 'K', 'M', 0xBC /* VK_OEM_COMMA */};
constexpr uint16_t kHaymakerKey = 0x11;  // VK_CONTROL, either

std::mutex g_lock;
const Path* g_playing = nullptr;
Clock::time_point g_started;
const Path* g_queued = nullptr;
std::array<bool, kPunches> g_down{};

bool Down(uint16_t vk) { return vk && (GetAsyncKeyState(vk) & 0x8000); }

// a key bound to some console control in the settings window is left to that binding
bool BoundElsewhere(uint16_t vk) {
    for (int c = 0; c < input::kControls; c++)
        for (uint16_t k : input::ControlKeys(c))
            if (k == vk) return true;
    return false;
}

void PunchKeys(input::Pad& pad) {
    const app::Settings& s = app::Get();
    const void* hwnd = app::Window();
    const bool keys_live = punch_keys && s.keyboard && hwnd && GetForegroundWindow() == hwnd && !app::OverlayOpen() &&
                           !KeyboardTypingOpen();
    std::lock_guard<std::mutex> hold(g_lock);
    const Clock::time_point now = Clock::now();
    if (keys_live) {
        const bool hay = Down(kHaymakerKey);
        for (int p = 0; p < kPunches; p++) {
            const bool d = Down(kKeys[p]) && !BoundElsewhere(kKeys[p]);
            if (d && !g_down[p]) {
                const Path* path = hay ? &kHaymakers[p] : &kPaths[p];
                if (!g_playing) g_playing = path, g_started = now;
                else g_queued = path;
            }
            g_down[p] = d;
        }
    } else {
        g_down = {};
        g_queued = nullptr;
    }
    while (g_playing) {
        float at = std::chrono::duration<float, std::milli>(now - g_started).count() / kStepMs;
        const Point* point = nullptr;
        for (const Point& pt : *g_playing) {
            if (!pt.steps) break;
            if (at < pt.steps) {
                point = &pt;
                break;
            }
            at -= pt.steps;
        }
        if (point) {
            pad.rx = int16_t(std::lround(point->x * 32767.0f));
            pad.ry = int16_t(std::lround(point->y * 32767.0f));
            return;
        }
        // the path is done: one step at rest (the game sees the stick let go), then the next
        if (at < 1) {
            pad.rx = pad.ry = 0;
            return;
        }
        g_playing = g_queued, g_queued = nullptr, g_started = now;
    }
}
}  // namespace

// controller 1's poll (test_pad.cpp), before netplay takes it
void KeyboardMousePad(input::Pad& pad) {
    if (mouse_punch == 1) PositionStick(pad);
    else SpeedStick(pad);
    PunchKeys(pad);
}

}  // namespace fn2
