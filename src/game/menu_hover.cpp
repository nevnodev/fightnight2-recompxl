// Mouse hover in the menus: a pointer, and the row under it highlighted.
//
// The front end's menus are cafeLib (EA's Flash-style APT library). Which clip is under the pointer APT answers itself:
// it keeps Flash's MovieClip.hitTest(x, y), asked here through the game's own call of ActionScript by name (0x19EDF0,
// which hands back the result as text). APT's hitTest takes the point in the clip's parent's space, so the stage point
// is first taken there through the ancestors' matrices (the clip's own object, caught on the way into hitTest; hidden
// clips, _visible 0, never count). Three kinds of list:
// - a menu of numbered rows (stdMenu: menuItem0.., drawn by their labels txtItem0..) in the screen's focus manager
//   (_root.gFM): the row under the pointer selected by name (selectItemByName), the cursor's click played first, so it
//   is redrawn highlighted and read out as a d-pad move would be;
// - a popup (stdPopup, btn0..): it keeps its own count of the highlighted button, so the pointed button is reached by
//   d-pad presses (HoverPad), as many as it is away;
// - a scroller of named controls (CfeItemScroller, its rows in m_localFM, a settings list): stepped by the d-pad,
//   one press at a time, toward the pointer while it is over the list's shown part and across its rows, one direction a
//   pointer move and never past the list's end.
//
// (APT's own mouse, the PC version's, is there too but switched off: the player's pointer at +0x1274/+0x1278, mouse
// words in its input queue 0x1BA6B0, roll overs from 0x1D39B0, behind the flags 0x394D14/15 the game's set-up leaves
// off. Turned on it lists too many clips (a 64-slot list, 0x1BE450, then loops for ever) and the rows' own onRollOver
// does nothing on menus that do not open downwards (stdMenu: m_bExpandDown), so it is left off.)
//
// The pointer is the mouse's movement (raw counts, as the punches take it in a fight; the Mac's window holds the mouse
// relative too) on the front end's 16:9 frame, the stage 640x480 over it, drawn as an arrow (GameInfo::ui) for 4 s after
// it last moved. Out of a fight only, and not in a LAN session (the menus there follow both players' controllers; this
// would move one side's only). A left click stays A (menu_mouse.cpp), so it picks the row highlighted. Off with
// FN2_MENU_HOVER=0.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <imgui.h>

#include "core/input.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace fn2 {
bool InFight();     // ultrawide.cpp
bool InputTrace();  // controls.cpp
namespace net {
bool On();  // netplay.cpp: a session is on
}

namespace {
constexpr float kStageW = 640.0f, kStageH = 480.0f;  // the APT stage the pointer is given in
constexpr float kFrameAspect = 16.0f / 9.0f;           // the front end's frame (ultrawide.cpp)
constexpr int kMaxRows = 24;
constexpr uint16_t kPadUp = 1u << input::kUp, kPadDown = 1u << input::kDown;

std::atomic<float> g_u{0.5f}, g_v{0.5f};          // the pointer on the frame, 0 to 1
std::atomic<float> g_win_w{1280}, g_win_h{720};  // the window, as ImGui last saw it
std::atomic<bool> g_moved{false};
std::atomic<int64_t> g_last_move_ms{-100000};

bool Enabled() {
    static const bool on = [] {
        const char* e = std::getenv("FN2_MENU_HOVER");
        return !(e && e[0] == '0');
    }();
    return on;
}

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// the front end's frame in the window: 16:9 in the middle
void Frame(float w, float h, float& x, float& y, float& fw, float& fh) {
    if (w / h > kFrameAspect) fh = h, fw = h * kFrameAspect;
    else fw = w, fh = w / kFrameAspect;
    x = (w - fw) * 0.5f, y = (h - fh) * 0.5f;
}

bool Active() { return Enabled() && !InFight() && !net::On(); }

// ActionScript by name: fn in the object at path, string arguments; its result as text
std::string CallAS(X86Context& ctx, const char* fn, const char* path, std::initializer_list<const char*> args) {
    static uint32_t buf = 0;
    constexpr uint32_t kSlot = 128, kOut = 6 * kSlot, kOutSize = 512;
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


std::atomic<int> g_pad_steps{0};                    // d-pad presses owed (down positive), HoverPad's
std::atomic<int> g_chase_dir{0}, g_chase_steps{0};  // Chase's direction and steps since the pointer last moved
std::atomic<bool> g_chase{false};                   // Chase stepped: look again once the step is done

// the display object at a path: hitTest's own (0x1C77F0) object, caught on the way in (0 when there is none)
std::atomic<bool> g_catch{false};
uint32_t g_caught = 0;
uint32_t ObjectAt(X86Context& ctx, const char* path) {
    g_caught = 0;
    g_catch = true;
    CallAS(ctx, "hitTest", path, {"0", "0"});
    g_catch = false;
    return g_caught;
}

bool IsClip(uint32_t o) {
    if (o < 0x10000) return false;
    const uint32_t type = kernel::R32(o + 4) & 0x3F;
    return type >= 0x0C && type <= 0x13;
}

// _visible: a float in the object's display data (+0x48, 0x2C into it; none is shown), as MovieClip's _visible
// getter (0x1CA0CE) reads it
bool Shown(uint32_t o) {
    const uint32_t cx = kernel::R32(o + 0x48);
    if (!cx) return true;
    float v;
    std::memcpy(&v, kernel::HostPtr(cx + 0x2C), sizeof v);
    return v != 0.0f;
}

// APT's hitTest(x, y) takes the point in the object's parent's space (0x1C6AB0 applies the object's own matrix
// only): the stage point is taken there through each ancestor's matrix (+0x10: a b c d tx ty), the outermost first.
// "1" over it, "0" not, "" no such object
std::string HitAt(X86Context& ctx, const char* path, float x, float y) {
    const uint32_t o = ObjectAt(ctx, path);
    if (!o) return "";
    uint32_t chain[16];
    int n = 0;
    for (uint32_t p = kernel::R32(o + 0x4C); n < 16 && IsClip(p); p = kernel::R32(p + 0x4C)) chain[n++] = p;
    if (!Shown(o)) return "0";  // hidden (a menu's spare rows), or in something hidden
    for (int k = 0; k < n; k++)
        if (!Shown(chain[k])) return "0";
    while (n-- > 0) {
        float m[6];
        std::memcpy(m, kernel::HostPtr(chain[n] + 0x10), sizeof m);
        const float det = m[0] * m[3] - m[1] * m[2];
        if (std::fabs(det) < 1e-6f) return "0";
        const float dx = x - m[4], dy = y - m[5];
        x = (m[3] * dx - m[2] * dy) / det;
        y = (-m[1] * dx + m[0] * dy) / det;
    }
    char sx[24], sy[24];
    std::snprintf(sx, sizeof sx, "%.2f", x);
    std::snprintf(sy, sizeof sy, "%.2f", y);
    return CallAS(ctx, "hitTest", path, {sx, sy});
}
}  // namespace

// typing.cpp, on the game thread: a popup (stdPopup) is up, as over the on-screen keyboard when a name is refused
bool PopupShown(X86Context& ctx) {
    const uint32_t pop = ObjectAt(ctx, "_root.gStdPopup");
    return pop && Shown(pop);
}

// controller 1's poll (punch_input.cpp): the mouse's counts out of a fight (x right, y up, sensitivity applied);
// true when the pointer took them
bool HoverMove(float cx, float cy) {
    if (!Active()) return false;
    if (cx == 0 && cy == 0) return true;
    float x, y, fw, fh;
    Frame(g_win_w, g_win_h, x, y, fw, fh);
    g_u = std::clamp(g_u + cx / fw, 0.0f, 1.0f);
    g_v = std::clamp(g_v - cy / fh, 0.0f, 1.0f);
    g_moved = true;
    g_chase_dir = 0, g_chase_steps = 0;
    g_last_move_ms = NowMs();
    return true;
}

// the stage position of an object's origin (its matrix, then each ancestor's)
bool OriginOf(uint32_t o, float& x, float& y) {
    x = y = 0;
    for (int n = 0; n < 17 && IsClip(o); n++, o = kernel::R32(o + 0x4C)) {
        float m[6];
        std::memcpy(m, kernel::HostPtr(o + 0x10), sizeof m);
        const float nx = m[0] * x + m[2] * y + m[4], ny = m[1] * x + m[3] * y + m[5];
        x = nx, y = ny;
    }
    return true;
}

// a scrollbar's lowest point on the stage, found by hitTest (once a scrollbar)
float BarFoot(X86Context& ctx, uint32_t bar, const std::string& path) {
    static uint32_t known = 0;
    static float foot = 1e9f;
    if (bar == known) return foot;
    known = bar, foot = 1e9f;
    float bx, by;
    if (!OriginOf(bar, bx, by)) return foot;
    for (float x = bx - 160.0f; x <= bx + 40.0f && foot > 1e8f; x += 3.0f) {
        if (HitAt(ctx, path.c_str(), x, by + 30.0f) != "1") continue;
        float y = by + 30.0f;
        while (y < 480.0f && HitAt(ctx, path.c_str(), x, y + 2.0f) == "1") y += 2.0f;
        foot = y;
    }
    if (InputTrace()) LOGR("fn2: menu hover: scrollbar at %.0f, %.0f reaches %.0f", bx, by, foot);
    return foot;
}

// a list inside a control (a scroller of settings, each row a control of its own with any name): its selected row
// (the control's getSelectedItem) is stepped up or down by the d-pad until the pointer is over it, one direction per
// pointer move (no seesaw in the gaps between rows, no running round a list that wraps)
void Chase(X86Context& ctx, const std::string& box, float gx, float gy, const char* sx, const char* sy) {
    if (g_pad_steps != 0) return;  // a step under way
    // cafeLib's CfeItemScroller keeps its rows in its own focus manager
    std::string row = CallAS(ctx, "getSelectedItem", (box + ".m_localFM").c_str(), {});
    if (row.compare(0, 7, "_level0") != 0) {
        if (InputTrace()) LOGR("fn2: menu hover: %s has no rows (\"%s\")", box.c_str(), row.c_str());
        return;
    }
    const std::string path = "_root" + row.substr(7);
    if (HitAt(ctx, path.c_str(), gx, gy) == "1") return;  // over the selected row
    const uint32_t o = ObjectAt(ctx, path.c_str());
    float ox, oy;
    if (!o || !OriginOf(o, ox, oy)) return;
    // the selected row's height where the pointer is across (none: the pointer is beside the rows)
    float top = 1e9f, bottom = -1e9f;
    for (float d = -40.0f; d <= 60.0f; d += 2.0f)
        if (HitAt(ctx, path.c_str(), gx, oy + d) == "1") top = std::min(top, oy + d), bottom = std::max(bottom, oy + d);
    if (top > bottom) return;
    if (gy >= top && gy <= bottom) return;  // over it, between its pieces
    // as far as the list's rows above and below it reach (a row and a half each, gaps counted in)
    const int index = std::atoi(CallAS(ctx, "getSelectedIndex", box.c_str(), {}).c_str());
    const std::string count_s = CallAS(ctx, "getItemCount", box.c_str(), {});
    const int count = count_s.empty() ? 1000 : std::atoi(count_s.c_str());
    const float reach = (bottom - top + 2.0f) * 1.5f;
    if (gy < top - index * reach || gy > bottom + (count - 1 - index) * reach) return;
    // and no further than the list shows: from its top (its origin) to its scrollbar's foot, when it has one
    float lx = 0, ly = 0, foot = 1e9f;
    if (const uint32_t l = ObjectAt(ctx, box.c_str()); l && OriginOf(l, lx, ly) && gy < ly - 4.0f) return;
    if (const uint32_t bar = ObjectAt(ctx, (box + ".m_refScrollbar").c_str())) foot = BarFoot(ctx, bar, box + ".m_refScrollbar");
    if (gy > foot + 4.0f) return;
    const int dir = gy < top ? -1 : 1;
    // a step that moved nothing (the list's end): no more until the pointer moves
    static std::string last_path;
    static float last_y = 0;
    if (g_chase_steps > 0 && path == last_path && std::fabs(oy - last_y) < 0.5f) g_chase_dir = 2;
    if (g_chase_dir && dir != g_chase_dir) return;
    if (++g_chase_steps > 40) return;
    g_chase_dir = dir;
    last_path = path, last_y = oy;
    if (InputTrace())
        LOGR("fn2: menu hover: %s, %s: %s (%d of %d, %.0f-%.0f; list %.0f-%.0f) %s", sx, sy, path.c_str(), index, count,
             top, bottom, ly, foot, dir < 0 ? "up" : "down");
    g_pad_steps = dir;
    g_chase = true;
}

// controller 1's poll, after HoverMove: the d-pad presses HoverStep asked for, each held 50 ms with 50 ms between
// ActionScript by name, for the other front end code (custom_tracks_screen.cpp): on the APT player's update only
std::string FrontEndCall(X86Context& ctx, const char* fn, const char* path, std::initializer_list<const char*> args) {
    return CallAS(ctx, fn, path, args);
}

void HoverPad(input::Pad& pad) {
    static int64_t until = 0;
    static bool down = false;
    const int64_t now = NowMs();
    if (now < until) {
        if (down) pad.buttons |= g_pad_steps > 0 ? kPadDown : kPadUp;
        return;
    }
    if (down) {  // released: one step done
        down = false;
        g_pad_steps += g_pad_steps > 0 ? -1 : 1;
        until = now + 50;
        return;
    }
    if (g_pad_steps == 0 || !Active()) {
        g_pad_steps = 0;
        return;
    }
    down = true;
    until = now + 50;
    pad.buttons |= g_pad_steps > 0 ? kPadDown : kPadUp;
}

// GameInfo::ui: the arrow, while the pointer is used (shown for 4 s after it last moved)
// the display object at an ActionScript path (0 when there is none), for menu_layer.cpp
uint32_t AptObject(X86Context& ctx, const char* path) { return ObjectAt(ctx, path); }
// the pointer on the front end's frame (0 to 1) while it is shown; moved: it moved since the last ask (menu_layer.cpp)
bool HoverPointer(float& u, float& v, bool& moved) {
    static float lu = -1, lv = -1;
    if (!Active() || NowMs() - g_last_move_ms > 4000) return false;
    u = g_u, v = g_v;
    moved = u != lu || v != lv;
    lu = u, lv = v;
    return true;
}

void HoverMouse();  // punch_input.cpp: the mouse's counts since the last take, to HoverMove
void HoverDraw() {
    ImGuiIO& io = ImGui::GetIO();
    g_win_w = io.DisplaySize.x, g_win_h = io.DisplaySize.y;
    if (Active()) HoverMouse();
    if (!Active() || NowMs() - g_last_move_ms > 4000) return;
    float x, y, fw, fh;
    Frame(io.DisplaySize.x, io.DisplaySize.y, x, y, fw, fh);
    const ImVec2 p(x + g_u * fw, y + g_v * fh);
    const float s = std::max(16.0f, fh / 26.0f);
    const ImVec2 a = p, b(p.x, p.y + s), c(p.x + s * 0.72f, p.y + s * 0.72f);
    ImDrawList* d = ImGui::GetForegroundDrawList();
    d->AddTriangleFilled(a, b, c, IM_COL32(255, 255, 255, 255));
    d->AddTriangle(a, b, c, IM_COL32(0, 0, 0, 255), 2.0f);
    static bool told = false;
    if (!told && InputTrace()) told = true, LOGR("fn2: menu hover: pointer drawn at %.0f, %.0f", p.x, p.y);
}

// on the game thread after APT's update: the row under a pointer that moved, selected
bool MenuLayerOn();  // menu_layer.cpp: our own menu takes the pointer
void HoverStep(X86Context& ctx) {
    static int64_t last = 0;
    if (MenuLayerOn()) return;
    if (g_chase && g_pad_steps == 0) g_chase = false, g_moved = true;  // a Chase step done: look again
    if (!g_moved || !Active()) return;
    const int64_t now = NowMs();
    if (now - last < 40) return;  // a few times a frame's worth at most
    last = now;
    g_moved = false;
    char sx[16], sy[16];
    std::snprintf(sx, sizeof sx, "%d", int(std::lround(g_u * kStageW)));
    std::snprintf(sy, sizeof sy, "%d", int(std::lround(g_v * kStageH)));
    const float gx = g_u * kStageW, gy = g_v * kStageH;
    // a popup (stdPopup) over the screen takes the pointer alone: its buttons btn0.. in its panel, which its own
    // UP/DOWN handler steps through (keeping its own count of the button A presses): the pointed button is reached by
    // d-pad presses (HoverPad), never by setting its focus directly
    if (const uint32_t pop = ObjectAt(ctx, "_root.gStdPopup"); pop && Shown(pop)) {
        if (g_pad_steps != 0) return;
        for (int k = 0; k < 5; k++) {
            if (HitAt(ctx, ("_root.gStdPopup.panel.btn" + std::to_string(k)).c_str(), gx, gy) != "1") continue;
            const std::string cur = CallAS(ctx, "getSelectedIndex", "_root.gStdPopup.FM", {});
            if (cur.empty() || !std::isdigit(static_cast<unsigned char>(cur[0]))) return;
            const int steps = k - std::atoi(cur.c_str());
            if (steps && InputTrace()) LOGR("fn2: menu hover: %s, %s over popup button %d: %+d", sx, sy, k, steps);
            g_pad_steps = steps;
            return;
        }
        return;
    }
    // the rows: the selected row's siblings by name, its name's number counted from 0 ("menuItem2": menuItem0,
    // menuItem1 ...), as cafeLib names its rows; its path starts _level0, which is _root
    const std::string sel = CallAS(ctx, "getSelectedItem", "_root.gFM", {});
    size_t end = sel.size(), digits = end;
    while (digits > 0 && std::isdigit(static_cast<unsigned char>(sel[digits - 1]))) digits--;
    if (sel.compare(0, 7, "_level0") != 0) {
        if (InputTrace()) LOGR("fn2: menu hover: no rows to point at (selected \"%s\")", sel.c_str());
        return;
    }
    if (digits == end) {  // a control that holds its own list (a scroller's settings): stepped to by the d-pad
        Chase(ctx, "_root" + sel.substr(7), gx, gy, sx, sy);
        return;
    }
    const std::string stem = "_root" + sel.substr(7, digits - 7);
    const size_t dot = stem.find_last_of('.');
    int misses = 0;
    for (int i = 0; i < kMaxRows && misses < 3; i++) {
        const std::string path = stem + std::to_string(i);
        std::string hit = HitAt(ctx, path.c_str(), gx, gy);
        if (hit.empty() || hit == "undefined") {  // no such row
            misses++;
            continue;
        }
        misses = 0;
        // a stdMenu row is drawn by its label (txtItemN beside it; the row itself has nothing drawn)
        if (hit != "1") hit = HitAt(ctx, (stem.substr(0, dot + 1) + "txtItem" + std::to_string(i)).c_str(), gx, gy);
        if (hit != "1") continue;
        if (path.substr(5) != sel.substr(7)) {  // not the row already highlighted
            const std::string name = path.substr(dot + 1);
            if (InputTrace()) LOGR("fn2: menu hover: %s, %s over %s: selected", sx, sy, path.c_str());
            // the cursor's click first, as a d-pad move plays it (the screen reader takes it as the start of a move)
            CallAS(ctx, "callGF", "_root.gMainScreen", {"PlayFeSfx", "id=updown"});
            CallAS(ctx, "selectItemByName", "_root.gFM", {name.c_str()});
        }
        return;
    }
}
}  // namespace fn2

// 0x1C77F0: MovieClip.hitTest; the object it is asked of, for ObjectAt
X86_EXTERN_FUNC(__imp__sub_001C77F0);
X86_FUNC(sub_001C77F0) {
    if (fn2::g_catch) fn2::g_caught = kernel::R32(ctx.esp + 4);
    __imp__sub_001C77F0(ctx, base);
}

namespace fn2 {
void TypingFrame(X86Context& ctx);  // typing.cpp
void MenuLayerStep(X86Context& ctx);  // menu_layer.cpp
void MyCornerStep(X86Context& ctx);   // custom_tracks_screen.cpp
void CustomTracksStep(X86Context& ctx);  // custom_tracks.cpp
}

// 0x1D5010 (thiscall on the APT player): its update; typing's popup check and the pointer's row after it
X86_EXTERN_FUNC(__imp__sub_001D5010);
X86_FUNC(sub_001D5010) {
    __imp__sub_001D5010(ctx, base);
    fn2::TypingFrame(ctx);
    fn2::MenuLayerStep(ctx);
    fn2::MyCornerStep(ctx);
    fn2::CustomTracksStep(ctx);
    fn2::HoverStep(ctx);
}
