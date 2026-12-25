#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"

namespace fn2::access {
void Init();  // src/game/access.cpp
}

namespace fn2 {
#ifdef __APPLE__
void MacUpdateCheck();  // src/game/update_mac.cpp
#endif
void TestPad(int port, input::Pad& pad);                 // test_pad.cpp: FN2_PAD_FILE
void CustomTracksLoad();                                // custom_tracks.cpp
bool ButtonPictures(uint32_t header, uint32_t palette);  // buttons.cpp
extern bool modern_buttons;                              // buttons.cpp
bool InFight();                                          // src/game/ultrawide.cpp
bool SaveImportWanted();  // src/game/save_import.cpp: --import-save, or a save dropped on the exe
int SaveImportRun();
#ifdef _WIN32
void StartBootWatch();  // src/game/watchdog.cpp: logs every thread when no frame comes at boot
#endif
void HoverDraw();  // src/game/menu_hover.cpp: the menus' pointer
void MenuLayerDraw();   // src/game/menu_layer.cpp: our own menus
void MenuLayerFonts();  // src/game/menu_layer.cpp: their font, from the disc
bool FrameHeld();                                        // src/game/ultrawide.cpp
float FrameShape(float chosen);                          // src/game/ultrawide.cpp
bool smooth_motion = true;                               // the setting
bool smooth_menus = false;                               // the setting: in-between frames in the menus too (trial)
bool skip_intro = false;                                 // the setting (src/game/movies.cpp)
extern bool hide_hud;                                    // src/game/hud.cpp
extern bool unlock_all;                                  // src/game/unlock.cpp
extern uint32_t classic_loading;                        // classic_loading.cpp
extern const char* const kClassicLoadingChoices[];
extern uint32_t custom_tracks;                          // custom_tracks.cpp
extern bool level_tracks;                               // custom_tracks.cpp
extern const char* const kCustomTracksChoices[];
extern uint32_t mouse_punch;                             // punch_input.cpp
uint32_t console_reverb = 1;  // the arena reverb: 0 off, 1 as the game sets it, 2 and 3 stronger
const char* const kConsoleReverbChoices[] = {"Off", "As the game sets it", "Stronger (+6 dB)", "Much stronger (+12 dB)",
                                             "Softer (-6 dB)", nullptr};
float ConsoleReverbLevel() {
    static const float kLevels[] = {0.0f, 1.0f, 2.0f, 4.0f, 0.5f};
    return kLevels[console_reverb < 5 ? console_reverb : 1];
}
extern uint32_t reverb_sound;  // ps2_reverb.cpp
extern const char* const kReverbSoundChoices[];
uint32_t ReverbIr(const float** lr, uint32_t* frames);
float ReverbIrGain();
extern bool punch_keys;                                  // punch_input.cpp
extern uint32_t voice_chat, voice_volume;                // src/game/voice.cpp
extern const char* const kVoiceChatChoices[];
extern const char* const kVoiceVolumeChoices[];
const char* const kMousePunchChoices[] = {"Stick speed (as before)", "Stick position (trackpad friendly)", nullptr};
bool HudKey(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);
bool PunchKeyMessage(uint32_t msg, uintptr_t wp, intptr_t lp);  // punch_input.cpp: the comma by message
bool TypingMessage(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);  // src/game/typing.cpp
bool OnlineTypingMessage(uint32_t msg, uintptr_t wp, intptr_t lp);  // src/game/menus.cpp: the online popups' typing
// the window's messages: characters for the on-screen keyboard while it is open, then F9 and F11
bool WindowMessage(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result) {
    PunchKeyMessage(msg, wp, lp);
    return OnlineTypingMessage(msg, wp, lp) || TypingMessage(hwnd, msg, wp, lp, result) || HudKey(hwnd, msg, wp, lp, result);
}


// the ring ropes, two ways: most rings draw them in sections of 653 indices by one vertex program (49 alike); the Staples
// Center draws its own ropes by another (131, 463 and 529 indices, four of each), its 653-index draws being something
// else there (found 2026-11-23 by leaving each program out on GPU-VM: XBE_DRAW_SKIP). Blended while the camera passes,
// they swept across the screen (Harry's recordings, 2026-11-22): GameInfo::interp_near_hold names them, so they are
// not matched to their neighbours, take the camera's move, and hold a step at the near plane. Named by the program's
// code: a handle is an address, B0003131 in one run and B0103131 in another
constexpr uint64_t kRopeProgram = 0x4D20D4D40AC2A60Full, kStaplesRopeProgram = 0xAF16804AB89E15AFull;
bool RopeDraw(uint64_t program, uint32_t /*texture*/, uint32_t count) {
    const bool rope = (program == kRopeProgram && count == 653) || program == kStaplesRopeProgram;
    if (rope) {
        static bool told[2] = {};
        bool& t = told[program == kStaplesRopeProgram];
        if (!t) t = true, LOGR("fn2: ring ropes named for in-between frames (program %016llX)",
                               static_cast<unsigned long long>(program));
    }
    return rope;
}

// GameInfo::interp_named_transform: the Staples Center's ropes are skinned, their sag bones in c-96 on and the
// transform in c84 to c87 (register 180, seen in a GPU-VM frame capture); the other ropes' program has it first
int RopeTransform(uint64_t program) { return program == kStaplesRopeProgram ? 180 : -1; }

// the fight steps 25 times a second (a present every second 50 Hz vertical blank): frames in between up to the frame cap,
// in a fight only (the front end's APT menus stay as drawn)
// and with smooth_menus the front end too (a trial: its moving parts blend as the fight's do)
bool SmoothNow() { return smooth_motion && (smooth_menus || InFight()); }

namespace {
constexpr uint16_t kMouseRight = 0x02, kBackspace = 0x08, kTab = 0x09, kEnter = 0x0D, kEscape = 0x1B,
                   kArrowLeft = 0x25, kArrowUp = 0x26, kArrowRight = 0x27, kArrowDown = 0x28, kLeftShift = 0xA0;

// The game's controls (My Corner > Options > Controls, configuration 1, the default): the left stick and the d-pad
// move; the right stick is Total Punch Control (straights, hooks and uppercuts by its gestures); LT leans and, with
// the right stick, punches to the body; RT blocks; A and White throw the signature punch; B and Black the illegal blow;
// X taunts; Y clinches; START pauses. On today's pad White and Black are LB and RB.
// The keys: WASD moves, the mouse is the right stick (its strokes the punches), Shift leans, the right mouse button
// blocks; Enter and Backspace choose and go back in the menus, F and G are A and B in a fight. The punches
// have keys of their own (punch_input.cpp: U O jabs, J L hooks, M period uppercuts, or the number pad's 7 9, 4 6, 1 3;
// Space for haymakers; either Ctrl blocks, aimed with the number pad), so the
// right stick's directions have none by default (IJKL before; the settings window can still bind them).
std::array<uint16_t, 2> Keys(int c) {
    using namespace input;
    switch (c) {
        case kLSUp: return {'W', 0};
        case kLSDown: return {'S', 0};
        case kLSLeft: return {'A', 0};
        case kLSRight: return {'D', 0};
        case kUp: return {kArrowUp, 0};
        case kDown: return {kArrowDown, 0};
        case kLeft: return {kArrowLeft, 0};
        case kRight: return {kArrowRight, 0};
        case kLT: return {kLeftShift, 0};       // lean, body punches
        case kRT: return {kMouseRight, 0};       // block (Space is the haymaker key; right Ctrl blocks too)
        case kA: return {kEnter, 'F'};           // signature punch; Enter selects in the menus
        case kB: return {kBackspace, 'G'};       // illegal blow; Backspace goes back in the menus
        case kX: return {'T', 0};                // taunt
        case kY: return {'C', 0};                // clinch (H is help in the menus: punch_input.cpp)
        case kWhite: return {'E', 0};            // signature punch (LB)
        case kBlack: return {'R', 0};            // illegal blow (RB)
        case kLThumb: return {'Z', 0};
        case kRThumb: return {'V', 0};
        case kBack: return {kTab, 0};
        case kStart: return {kEscape, 'P'};      // pause
        default: return {0, 0};
    }
}

// after the settings load: FN2_MODERN_BUTTONS (1 or 0) overrides it, for the headless harness, which has no settings file
void Init() {
    if (SaveImportWanted()) std::exit(SaveImportRun());  // a PS2 or Xbox save imported, and no game
    if (const char* e = std::getenv("FN2_SKIP_INTRO"); e && *e) skip_intro = *e == '1';
    if (skip_intro) LOGR("fn2: the intro movies are skipped (skip_intro)");
    if (const char* e = std::getenv("FN2_HIDE_HUD"); e && *e) hide_hud = *e == '1';
    if (const char* e = std::getenv("FN2_UNLOCK_ALL"); e && *e) unlock_all = *e == '1';
    if (unlock_all) LOGR("fn2: everything unlocked (unlock_all)");
    if (const char* e = std::getenv("FN2_SMOOTH_MOTION"); e && *e) smooth_motion = *e == '1';
    if (const char* e = std::getenv("FN2_SMOOTH_MENUS"); e && *e) smooth_menus = *e == '1';
    if (hide_hud) LOGR("fn2: the HUD is hidden (hide_hud)");
    if (const char* e = std::getenv("FN2_MODERN_BUTTONS"); e && *e) {
        modern_buttons = *e == '1';
        LOGR("fn2: FN2_MODERN_BUTTONS=%c", *e);
    }
#ifdef _WIN32
    StartBootWatch();
#endif
    access::Init();  // the built-in screen reader (src/game/access.cpp)
#ifdef __APPLE__
    MacUpdateCheck();  // the update feed, when FightNight2-updates.txt names one (src/game/update_mac.cpp)
#endif
}
}  // namespace
}  // namespace fn2

// what the runtime asks of the game; strings must be set, hooks may stay null
const app::GameInfo app::kGame = {
    .title = L"Fight Night Round 2",      // window and splash
    .short_title = L"Fight Night Round 2",  // message boxes
    .name = L"FightNight2",               // window classes, crash dumps, handover event
    .log = "fightnight2",                 // log file prefix
    .settings = "settings.toml",          // settings file beside the exe
    .splash = L"splash",                  // optional splash.png or splash.bmp beside the exe
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xbe with its folders beside it.",
    .images = {{"default.xbe", "FightNight2"}},  // each recompiled xbe and its exe, for title launches
    .options = {                          // game settings kept in the settings file
        {"modern_buttons", &fn2::modern_buttons, nullptr, "Modern button pictures",
         "Today's Xbox pad in the prompts and on the controls page (A B X Y on dark discs, Menu for START, LB and RB for "
         "White and Black); off, the original controller's. With the keyboard the keys show whatever this says."},
        {"skip_intro", &fn2::skip_intro, nullptr, "Skip intro movies",
         "Start at the title screen: the EA Sports logo and the intro movie are left out."},
        {"hide_hud", &fn2::hide_hud, nullptr, "Hide the HUD",
         "The fight's health and stamina bars and round card left out (the pause menu's HUD switch, held off). F9 in "
         "play switches it."},
        {"unlock_all", &fn2::unlock_all, nullptr, "Unlock everything",
         "Every venue, boxer, and Create Champ and fight store item available. Your save keeps its own progress: turned "
         "off, the game is as you left it. Takes effect as each menu is opened."},
        {"smooth_motion", &fn2::smooth_motion, nullptr, "Smooth motion",
         "In a fight, frames in between the game's own (it moves 50 times a second) up to the frame cap; the game's speed "
         "is unchanged. Needs a frame cap above 50 to show: 100 or more (on a 280 Hz screen, 140 or 280). Off, the fight "
         "is shown as the game draws it."},
        {"smooth_menus", &fn2::smooth_menus, nullptr, "Smooth motion in the menus",
         "A trial: the in-between frames of Smooth motion in the menus too (the boxers and camera behind them, sliding "
         "panels). Needs Smooth motion on. Off, the menus are shown as the game draws them."},
        {"classic_loading", nullptr, &fn2::classic_loading, "Classic loading screens",
         "The loading screen before a fight stays up for a while, as the Xbox's disc took, so its music is heard (the "
         "song's loading loop, or a custom track's .load1 and .load2). Off, the fight starts as soon as the PC has "
         "loaded it, in about a second.", fn2::kClassicLoadingChoices},
        {"custom_tracks", nullptr, &fn2::custom_tracks, "Custom tracks",
         "Your own songs, in the \"custom tracks\" folder beside the game (see the readme), in the menus, on the "
         "loading screens and in the ring entrances: off, alone, or with the game's own songs. Each song can be "
         "switched off in My Corner > CUSTOM TRACKS.", fn2::kCustomTracksChoices},
        {"level_tracks", &fn2::level_tracks, nullptr, "Level custom tracks",
         "Each custom song is brought to the loudness of the game's own songs (-10.6 LUFS): a louder one turned down, a "
         "quieter one up, with its few loudest peaks held just under full scale. Off, each plays as it was mastered."},
        // the reverb's level is no longer a setting (NevEd 2026-12-25): always as the game sets it (console_reverb 1)
        {"reverb_sound", nullptr, &fn2::reverb_sound, "Arena reverb",
         "The reverb on punches, the crowd and the other fight sounds: the PS2's, the \"Studio Large\" reverb its "
         "sound chip played in every venue, or the Xbox's, set for each venue.", fn2::kReverbSoundChoices},
        {"voice_chat", nullptr, &fn2::voice_chat, "Voice chat",
         "Talk with the other player in a LAN or online fight, from controller select to the end. Push to talk: hold "
         "the ` key (left of 1, under Esc) while you speak. Open mic: you are heard whenever you speak louder than the "
         "room. Off: the microphone stays closed and the other player is not heard. The microphone is your system's "
         "default one, and it is open only during a session.", fn2::kVoiceChatChoices},
        {"voice_volume", nullptr, &fn2::voice_volume, "Voice chat volume",
         "How loud the other player's voice plays.", fn2::kVoiceVolumeChoices},
        {"mouse_punch", nullptr, &fn2::mouse_punch, "Mouse punching",
         "Stick position: the mouse moves the right stick's point and it springs back to the middle when the mouse "
         "rests, so a punch is one stroke and a pause (sweep round for hooks and uppercuts); made for trackpads. "
         "Stick speed: how fast the mouse moves is how far the stick is pushed, as before.", fn2::kMousePunchChoices},
        {"punch_keys", &fn2::punch_keys, nullptr, "Punch keys",
         "Every punch on one key, the letters laid out as the number pad: U and O jabs, J and L hooks, M and period "
         "uppercuts (left and right), or on the number pad (NumLock on) 7 and 9 jabs, 4 and 6 hooks, 1 and 3 uppercuts; "
         "with Space the haymaker, with left Shift to the body. Either Ctrl or right Shift blocks, aimed with U I O or 7 "
         "8 9 (up-left, up, up-right) and J K L or 4 5 6 (down-left, down, down-right): up and down guard the head and "
         "body, the diagonals parry. A key bound to something else in Controls keeps that binding."},
    },
    .load = nullptr,                      // reads more from the settings file's toml::table
    .save = nullptr,                      // writes more into it
    .init = fn2::Init,                    // after the settings load, before the window and boot
    .loaded = fn2::CustomTracksLoad,      // custom tracks: the songs rebuilt in the game's format before it starts
    .window = [](void*) { fn2::MenuLayerFonts(); },  // the game window is up: our menus' font (menu_layer.cpp)
    .message = fn2::WindowMessage,        // typing on the on-screen keyboard; F9: hide_hud
    .ui = [](double) { fn2::MenuLayerDraw(); fn2::HoverDraw(); },  // ImGui drawing each frame: the menus' pointer (menu_hover.cpp)
    .pad = fn2::TestPad,                  // FN2_PAD_FILE (tests): controller 1 held from a file
    .rumble = nullptr,                    // changes a rumble before it is set
    // src/game/achievements.cpp awards them ("0=1": no memory condition of their own)
    .achievements = {
        {"first_win", "Turning Pro", "Win your first professional fight in Career.", 10, "0=1"},
        {"first_ko", "Lights Out", "Win a Career fight by knockout.", 10, "0=1"},
        {"ten_wins", "Contender", "Win 10 professional fights in one Career.", 25, "0=1"},
        {"ten_kos", "Knockout Artist", "Score 10 knockouts in one Career.", 25, "0=1"},
        {"unbeaten", "Perfect Record", "Go 10-0 as a professional.", 50, "0=1"},
        {"champion", "Champion", "Win a title belt in Career.", 50, "0=1"},
        {"undisputed", "Undisputed", "Hold three title belts at once.", 100, "0=1"},
        {"create_champ", "Self Made", "Create a champ.", 10, "0=1"},
        {"fight_store", "Dressed to Win", "Buy something in the fight store.", 10, "0=1"},
        {"hang_up", "Hang Them Up", "Retire a boxer at the end of a Career.", 25, "0=1"},
    },
    .reverb_send = 11,  // EA's DSP image reads FXSEND_0 for its I3DL2 reverb: punches, crowd and venue sounds send there
    .reverb_level = fn2::ConsoleReverbLevel,  // the console_reverb setting
    .reverb_ir = fn2::ReverbIr,               // the reverb_sound setting (ps2_reverb.cpp)
    .reverb_ir_gain = fn2::ReverbIrGain,      // the PS2's own level for it
    .squeeze_screen_programs = true,      // the 2D drawn by flat matrix programs (the fight's HUD, APT) kept 16:9 on a wider frame
    .edge_halves = true,                  // the knockdown vignette, drawn in halves from each edge to the middle, spans the frame
    .sharpen_2d = true,                   // the menus' TTF text, the HUD and the button pictures redrawn sharp (Settings::sharp_2d)
    .languages = {1, 3, 4},               // English, German, French: locale\*.loc and the movies' .nfx, .ger, .fre
    .pal_console = true,                  // a PAL-only disc (region 4): a PAL console with PAL 60 Hz on
    .mouse_look = true,                   // the mouse plays the right stick: Total Punch Control's punches
    .mouse_direct = true,                 // ...through punch_input.cpp (stick position or speed, the mouse_punch setting)
    .default_keys = fn2::Keys,            // the keys above
    .texture_bound = fn2::ButtonPictures,  // buttons.cpp: today's pad and the keyboard's keys in the prompts
    .step_interpolation = fn2::SmoothNow,  // smooth_motion: frames in between in a fight
    .interp_pieces = false,               // the ring ropes are rebuilt each step: unmatched draws stay at their step
    .interp_near_hold = fn2::RopeDraw,    // a rope at the near plane: that step shown as drawn
    .interp_bones_at_step = true,         // the boxers pose at the game's 50 a second, moving smoothly with the camera
    .interp_named_transform = fn2::RopeTransform,  // where the Staples Center's skinned ropes keep their transform
    .auto_fills_screen = true,            // "from the screen's shape" fills an ultrawide screen (src/game/ultrawide.cpp)
    .aspect_live = true,                  // the aspect setting applies at once (src/game/ultrawide.cpp)
    .frame_aspect = fn2::FrameShape,      // the front end at 16:9, a fight at the setting's shape
    .bars_backdrop = fn2::FrameHeld,      // the menus and cutscenes at 16:9: a dimmed, blurred copy of the frame at the sides
    .widen_ms = 600,                      // 16:9 menus to an ultrawide fight: the sides open out over 0.6 s (no snap)
    .vblank_hz = 50,                      // PAL 50 Hz: the game steps a 50th of a second a frame (0x37DE1C +0.02)
    // optional, after these: .achievements (conditions on guest memory), .same_code (other releases' xbe SHA-1s with
    // the same code), .wheel (what a steering wheel's force feedback follows)
};
