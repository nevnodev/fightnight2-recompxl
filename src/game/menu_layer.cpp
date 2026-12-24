// Our own menus, drawn over the front end in the game's style instead of by its APT menu widget (which draws at most
// six rows on the title). First screen: the title menu, with PLAY NOW .. EA EXTRAS as the game has them plus NETPLAY
// and QUIT GAME, seven rows.
//
// How it sits on the game: while the title is up and idle (no popup or online menu of menus.cpp's), the game's own
// menu (_root.gMainScreen.m_mainMenu, its tapes and labels) is hidden (stdMenu.hide) and its input held back from it
// (the d-pad, the left stick and A; B and Y still reach the game: B asks to quit, Y is help). Our rows are drawn each
// frame (GameInfo::ui) on the front end's 640x480 stage over its 16:9 frame; a row's A calls the game's own function
// for it (goPlayNow ...), as the widget's row would. Moves play the game's updown sound, A its confirm, and every row
// is said through the screen reader. The pointer (menu_hover.cpp) highlights the row under it; a click is A.
// The label font is the game's own Rockwell Bold (FEAPT\rockwell.ttf on the disc), read when the window opens.
// Off with FN2_OWN_MENUS=0 (the old six-row title, NETPLAY in GAME MODES).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <imgui.h>

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "kernel/disc.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

void Speak(const char* utf8);  // access.cpp: said through the screen reader, and logged
void MenuOwnFocus(const char* focus);  // access_menu.cpp: read with the screen's name
void MenuOwnShown(const char* focus);  // access_menu.cpp: what it was gathering is dropped

namespace fn2 {
std::string Screen();                                    // screens.cpp
bool InFight();                                          // ultrawide.cpp
bool HoverPointer(float& u, float& v, bool& moved);      // menu_hover.cpp
uint32_t AptObject(X86Context& ctx, const char* path);  // menu_hover.cpp
std::string MenuAskAS(X86Context& ctx, const char* fn, const char* path, std::initializer_list<const char*> args);  // menus.cpp
bool TitleIdle();                                        // menus.cpp: no popup or online menu of ours up
bool TitleOwnMenuUp();                                   // menus.cpp: an online menu of ours up (NETPLAY ...)
void TitleNetplay(X86Context& ctx);                      // menus.cpp: the NETPLAY menu
void TitleQuit(X86Context& ctx);                         // menus.cpp: the quit question
namespace net {
bool On();
}

bool OwnMenus() {
    static const bool on = [] {
        const char* e = std::getenv("FN2_OWN_MENUS");
        return !(e && e[0] == '0');
    }();
    return on;
}

namespace {
constexpr float kStageW = 640.0f, kStageH = 480.0f, kFrameAspect = 16.0f / 9.0f;
// the title's rows on the stage, where the game's own six tapes are (its labels' centres, measured); the seventh
// row a step below them on a tape of ours. The game's tapes are drawn by its screen and stay (they have no names to
// reach them by); its labels are hidden and ours drawn over the tapes instead.
constexpr float kRow0 = 89.6f, kRowStep = 37.35f, kTapeH = 25.0f, kTextX = 123.0f, kFontStage = 21.0f;
constexpr int kGameTapes = 6;

struct Row {
    const char* text;
    const char* say;
    const char* fn;  // the title movie's function for it (_root.gMainScreen), or null: ours
};
const Row kTitle[] = {
    {"PLAY NOW", "Play now", "goPlayNow"},
    {"CREATE CHAMP", "Create champ", "goCreateBoxer"},
    {"GAME MODES", "Game modes", "goGameModes"},
    {"MY CORNER", "My corner", "goMyCorner"},
    {"EA\xE2\x84\xA2 EXTRAS", "E A extras", "goEAExtras"},
    {"NETPLAY", "Netplay", nullptr},
    {"QUIT GAME", "Quit game", nullptr},
};
constexpr int kRows = int(sizeof kTitle / sizeof kTitle[0]);
constexpr int kNetplay = 5, kQuit = 6;

ImFont* g_font = nullptr;
std::vector<uint8_t> g_font_data;

std::atomic<bool> g_on{false};      // our title menu is up (drawn, and takes the input)
std::atomic<int> g_sel{0};          // its highlighted row
std::atomic<int> g_moves{0};        // d-pad steps owed by the pad (down positive), done on the game thread
std::atomic<bool> g_press{false};   // A pressed
std::atomic<int> g_point{-1};       // the row the pointer moved onto (-1 none)
std::atomic<int64_t> g_shown_ms{0};  // when it came up, for its fade
int g_left = -1;                    // a row was chosen: the frames since (the screen is about to change)

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void Frame(float w, float h, float& x, float& y, float& fw, float& fh) {
    if (w / h > kFrameAspect) fh = h, fw = h * kFrameAspect;
    else fw = w, fh = w / kFrameAspect;
    x = (w - fw) * 0.5f, y = (h - fh) * 0.5f;
}

// the right end of row i's tape on the stage, and its teeth: fixed per row, as the game's tapes differ
float TapeEnd(int i) {
    static const float ends[] = {275, 288, 271, 279, 282, 268, 252, 276, 284};
    return ends[i % 9];
}
uint32_t Hash(uint32_t x) {
    x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
    return x;
}

void DrawTape(ImDrawList* d, int i, float ox, float oy, float sx, float sy, float alpha) {
    auto P = [&](float x, float y) { return ImVec2(ox + x * sx, oy + y * sy); };
    const float cy = kRow0 + float(i) * kRowStep, top = cy - kTapeH * 0.5f, bot = cy + kTapeH * 0.5f;
    const float end = TapeEnd(i);
    const auto a = [&](int v) { return int(float(v) * alpha); };
    const ImU32 paper = IM_COL32(218, 217, 213, a(255)), shade = IM_COL32(40, 36, 30, a(90));
    // the torn right end: teeth from top to bottom
    std::vector<ImVec2> teeth;
    const int n = 7;
    for (int k = 0; k <= n; k++) {
        const float y = top + (bot - top) * float(k) / float(n);
        const float j = float(Hash(uint32_t(i * 31 + k)) % 100) / 100.0f;
        teeth.push_back(ImVec2(end - 2.0f + j * 9.0f - (k % 2 ? 5.0f : 0.0f), y));
    }
    // the shadow, then the body (a rectangle to the teeth's innermost point), then each tooth as a triangle
    float inner = end + 20;
    for (auto& t : teeth) inner = std::min(inner, t.x);
    for (int pass = 0; pass < 2; pass++) {
        const float dx = pass ? 0.0f : 1.5f, dy = pass ? 0.0f : 2.0f;
        const ImU32 col = pass ? paper : shade;
        d->AddRectFilled(P(0 + dx, top + dy), P(inner + dx, bot + dy), col);
        for (int k = 0; k < n; k++) {
            const ImVec2 t0 = teeth[size_t(k)], t1 = teeth[size_t(k) + 1];
            d->AddTriangleFilled(P(inner + dx, t0.y + dy), P(t0.x + dx, t0.y + dy), P(t1.x + dx, t1.y + dy), col);
            d->AddTriangleFilled(P(inner + dx, t0.y + dy), P(t1.x + dx, t1.y + dy), P(inner + dx, t1.y + dy), col);
        }
    }
    // the weave: faint dots in rows, as the game's tape
    // light at the top, greyer below, as the game's crumpled cloth
    d->AddRectFilledMultiColor(P(0, top), P(inner, bot), IM_COL32(255, 255, 255, a(60)), IM_COL32(255, 255, 255, a(60)),
                               IM_COL32(90, 88, 84, a(50)), IM_COL32(90, 88, 84, a(50)));
    const ImU32 dot = IM_COL32(120, 119, 114, a(150));
    const float dw = std::max(1.0f, 0.9f * sx);
    for (float y = top + 1.8f; y < bot - 1.2f; y += 2.6f)
        for (float x = 1.0f + std::fmod(y * 1.3f, 2.6f); x < inner - 1.0f; x += 2.6f) {
            const ImVec2 p = P(x, y);
            d->AddRectFilled(p, ImVec2(p.x + dw, p.y + dw), dot);
        }
    // a crease or two
    const ImU32 crease = IM_COL32(120, 116, 108, a(110));
    for (int k = 0; k < 2; k++) {
        const float x = 40.0f + float(Hash(uint32_t(i * 7 + k + 100)) % 200);
        d->AddLine(P(x, top + 2), P(x + 3, bot - 3), crease, std::max(1.0f, 0.6f * sx));
    }
}

void DrawAButton(ImDrawList* d, ImVec2 c, float r, float alpha) {
    const auto a = [&](int v) { return int(float(v) * alpha); };
    d->AddCircleFilled(c, r * 1.12f, IM_COL32(20, 20, 20, a(255)), 32);
    d->AddCircleFilled(c, r, IM_COL32(40, 160, 40, a(255)), 32);
    d->AddCircleFilled(ImVec2(c.x - r * 0.25f, c.y - r * 0.3f), r * 0.55f, IM_COL32(120, 220, 110, a(90)), 24);
    ImFont* f = g_font ? g_font : ImGui::GetFont();
    const float size = r * 1.5f;
    const ImVec2 ts = f->CalcTextSizeA(size, 1e9f, 0, "A");
    d->AddText(f, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), IM_COL32(15, 15, 15, a(255)), "A");
}

}  // namespace

// the game's Rockwell Bold from the disc, before the renderer builds the font atlas (GameInfo::window)
void MenuLayerFonts() {
    if (!OwnMenus()) return;
    const kernel::Disc* disc = kernel::MountedDisc();
    if (!(disc && disc->Load("FEAPT\\rockwell.ttf", g_font_data)) && !kernel::ReadGameFile("D:\\FEAPT\\rockwell.ttf", g_font_data)) {
        LOGW("fn2: own menus: FEAPT\\rockwell.ttf not read; the default font draws them");
        return;
    }
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    cfg.OversampleH = 2;
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2122, 0x2122, 0};
    const float px = std::clamp(std::round(kFontStage / kStageH * float(app::Desktop().height)), 16.0f, 120.0f);
    g_font = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(g_font_data.data(), int(g_font_data.size()), px, &cfg, ranges);
    LOGR("fn2: own menus: the game's Rockwell at %.0f px", px);
}

bool MenuLayerOn() { return g_on; }

// each poll of controller 1: while our menu is up, its moves and A are ours and never reach the game
void MenuLayerPad(input::Pad& pad) {
    static int held = 0;        // the direction held (-1 up, 1 down)
    static int64_t next = 0;    // when it repeats
    static bool a_was = true;   // an A held as the menu comes up is not a press
    static bool a_ours = false; // the A that chose a row: held back from the game until it is let go
    const bool a_now = pad.analog[input::kA - input::kA] > 128;
    if (a_ours) {
        if (a_now) pad.analog[input::kA - input::kA] = 0;
        else a_ours = false;
    }
    if (!g_on) {
        held = 0;
        a_was = true;
        return;
    }
    int dir = 0;
    if ((pad.buttons & (1u << input::kUp)) || pad.ly > 16000) dir = -1;
    if ((pad.buttons & (1u << input::kDown)) || pad.ly < -16000) dir = 1;
    const int64_t now = NowMs();
    if (dir && dir != held) g_moves += dir, next = now + 380;
    else if (dir && now >= next) g_moves += dir, next = now + 110;
    held = dir;
    const bool a = a_now;
    if (a && !a_was) g_press = true, a_ours = true;
    a_was = a;
    pad.buttons &= uint16_t(~0x0Fu);
    pad.lx = pad.ly = 0;
    pad.analog[input::kA - input::kA] = 0;
}

// the game thread, each APT update: our menu up or down with the title, the game's own hidden, the rows' actions
void MenuLayerStep(X86Context& ctx) {
    if (!OwnMenus()) return;
    const bool title = Screen() == "MAINMENU" && !InFight() && !net::On();
    if (!title) g_left = -1;
    // back from another screen (or from NETPLAY's menus) the title starts on PLAY NOW, as the game's own title does
    // (its initGUI selects menuItem0 each time); a popup over it (the quit question, help) keeps the row
    static bool fresh = true;
    if (!title || TitleOwnMenuUp()) fresh = true;
    if (g_left >= 0 && ++g_left > 600) g_left = -1;  // the screen never changed (a row that leads nowhere): back
    const bool want = title && g_left < 0 && TitleIdle();
    if (want != g_on) {
        if (want) {
            g_moves = 0, g_press = false, g_point = -1;
            if (fresh) g_sel = 0, fresh = false;
            g_shown_ms = NowMs();
            // said at once, on a new visit too (the reader's own gathering of the title's texts waits for the screen's
            // animations to end, seconds later): what it was gathering is dropped
            MenuOwnFocus(kTitle[g_sel].say);
            MenuOwnShown(kTitle[g_sel].say);
            ::Speak((std::string("Main menu. ") + kTitle[g_sel].say).c_str());
            LOGR("fn2: own menus: the title menu up (row %d)", int(g_sel));
        } else {
            LOGR("fn2: own menus: the title menu down");
        }
        g_on = want;
    }
    if (!g_on) return;
    // the game's own menu stays hidden: shown again whenever its screen builds it (initGUI)
    static int64_t last_hide = 0;
    const int64_t now = NowMs();
    if (now - last_hide > 250) {
        last_hide = now;
        MenuAskAS(ctx, "hide", "_root.gMainScreen.m_mainMenu", {});
    }
    int sel = g_sel;
    const int moves = g_moves.exchange(0);
    const int point = g_point.exchange(-1);
    int to = sel;
    if (moves) to = ((sel + moves) % kRows + kRows) % kRows;  // round from the top to the bottom, as the game's menus
    if (point >= 0) to = point;
    if (to != sel) {
        g_sel = sel = to;
        MenuAskAS(ctx, "callGF", "_root.gMainScreen", {"PlayFeSfx", "id=updown"});
        MenuOwnFocus(kTitle[sel].say);
        ::Speak(kTitle[sel].say);
    }
    if (!g_press.exchange(false)) return;
    const Row& r = kTitle[sel];
    LOGR("fn2: own menus: %s", r.say);
    // the game's own "forward" whoosh, as its title rows play; the quit question its confirm
    MenuAskAS(ctx, "callGF", "_root.gMainScreen", {"PlayFeSfx", sel == kQuit ? "id=confirm" : "id=forward"});
    g_on = false;
    g_left = 0;
    if (sel == kNetplay) {
        g_left = -1;  // the title stays: NETPLAY's menus come up over it
        TitleNetplay(ctx);
    } else if (sel == kQuit) {
        g_left = -1;
        TitleQuit(ctx);
    } else {
        MenuAskAS(ctx, r.fn, "_root.gMainScreen", {});
    }
}

// each frame inside the ImGui frame
void MenuLayerDraw() {
    if (!g_on) return;
    ImGuiIO& io = ImGui::GetIO();
    float fx, fy, fw, fh;
    Frame(io.DisplaySize.x, io.DisplaySize.y, fx, fy, fw, fh);
    const float sx = fw / kStageW, sy = fh / kStageH;
    const float alpha = std::clamp(float(NowMs() - g_shown_ms) / 180.0f, 0.0f, 1.0f);
    // the pointer: the row under it, as it moves
    float u, v;
    bool moved = false;
    if (HoverPointer(u, v, moved) && moved) {
        const float gx = u * kStageW, gy = v * kStageH;
        for (int i = 0; i < kRows; i++) {
            const float cy = kRow0 + float(i) * kRowStep;
            if (gy >= cy - kRowStep * 0.5f && gy < cy + kRowStep * 0.5f && gx < TapeEnd(i) + 10.0f) {
                if (i != g_sel) g_point = i;
                break;
            }
        }
    }
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    ImFont* f = g_font ? g_font : ImGui::GetFont();
    const float size = kFontStage * sy;
    const int sel = g_sel;
    for (int i = 0; i < kRows; i++) {
        if (i >= kGameTapes) DrawTape(d, i, fx, fy, sx, sy, alpha);
        const float cy = kRow0 + float(i) * kRowStep;
        const char* t = kTitle[i].text;
        const ImVec2 ts = f->CalcTextSizeA(size, 1e9f, 0, t);
        float x = fx + kTextX * sx;
        const float y = fy + cy * sy - ts.y * 0.5f + size * 0.04f;
        const auto a = [&](int c) { return int(float(c) * alpha); };
        if (i == sel) {
            const float r = 9.5f * sy;
            DrawAButton(d, ImVec2(x + r, fy + cy * sy), r, alpha);
            x += r * 2.0f + 3.0f * sx;
            d->AddText(f, size, ImVec2(x + 1, y + 1), IM_COL32(255, 255, 255, a(90)), t);
            d->AddText(f, size, ImVec2(x, y), IM_COL32(168, 32, 26, a(255)), t);
        } else {
            d->AddText(f, size, ImVec2(x, y + std::max(1.0f, sy)), IM_COL32(255, 255, 255, a(110)), t);
            d->AddText(f, size, ImVec2(x, y), IM_COL32(72, 70, 68, a(255)), t);
        }
    }
}

}  // namespace fn2
