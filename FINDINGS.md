# Fight Night Round 2 recomp - findings

What the work has established, by topic. PROGRESS.md has the dated log with the evidence for each item. Each item
is marked **[console]** (how the Xbox, its XDK or the runtime behaves: the fix is in the SDK) or **[game]** (this
game's own code and data, with its addresses).

## The image
- **[game]** One xbe, `default.xbe` (SHA-1 8edb378c6f3d9f984751c0a58060485bda189c76, 3,555,328 bytes), title 0x45410055
  "EA SPORTS FN 2", region flags 4 (PAL), built 2005-01-25, from the "Europe (En,Fr,De)" disc. Base 0x10000, entry
  0x2491C4, kernel thunk 0x2D4520.
- **[game]** Sections: .text, D3D, XGRPH, DSOUND, XPP (code); .rdata, .data, DOLBY, $$XTIMAGE, $$XSIMAGE, dspimage,
  .XTLID.
- **[game]** Libraries are all 1.0.5849 QFE 1 (XGRAPHC QFE 9): XAPILIB, XBOXKRNL, D3D8 (not LTCG), XGRAPHC, DSOUND,
  LIBCMT, LIBCPMT. No network libraries. EA code linked in: EAGL (renderer), APT (front end), VP6 (movies), AEMS
  (audio), Dolby.
- **[game]** The scan finds 130 of 278 functions and 10 of 13 data. By hand (config/fightnight2.toml):
  IDirectSoundBuffer_Pause 0x2C4374 (.XTLID 0xB0057) and D3D_PresentInterval 0x2BE72C (render state 127). The two
  DSound stream vtables stay unknown: DirectSoundCreateStream is not found either, and no stream call has trapped.

## Data
- **[game]** VIV4/BIGF archives with `.bh` headers (`render/boxers`, `render/enviro`, `render/actors`, `preload`,
  `feapt`), AEMS banks (`audio/aems`), music .bnk, speech .big/.csi/.evt, `locale/*.loc|euk|fre|ger`. The game opens
  optional `.bh` files that are not on the disc (fe\art\xfonts.bh, feapt\cafe.bh ...) and falls back to the .bin or
  .viv: harmless "missing" lines in the log.
- **[game]** Movies `fe/movies/*.nfx` (English) and `.fre`/`.ger`: EA VP6 in SCHl/MVhd containers, 640x480, decoded by
  the game's own code. They play headless with no SDK support.

## Front end and the smoke route
- **[game]** First boot: EA Sports logo movie, intro movie, title screen (START), an autosave question (A = Yes), main
  menu (Play Now, Create Champ, Game Modes, My Corner, EA Extras). Play Now: Select Corner, Select Boxer (twice;
  Hopkins and Wright by default), Select Venue (Staples Center), loading, walk-in (A skips), round 1.
- **[game]** Draws a frame headless: menus 45 to 130, Select Boxer about 255 (3D boxers), Select Venue about 67, the
  fight about 290 to 320.

## Rendering
- **[game]** Headless at 640x576 (PAL). No RunPushBuffer or CreatePushBuffer linked. EAGL writes raw commands between
  D3DDevice_BeginPush (0x2AF410) and EndPush (0x2AF430) at 9 sites from 0x210F20 to 0x22103C; the runtime's EndPush
  decoder runs them, with no stop or dropped primitive logged. MakeSpace (0x2AF8D0) is called only from the D3D
  library.
- **[game]** Ghidra PushBufferScan: no NV2A command stores in game code outside the 9 BeginPush/EndPush functions
  (0x210EB0 to 0x220C00, SET_BEGIN_END 0x417FC). No recorded push buffers.

- Vertex program handles are addresses the game allocates (record address | 1) and move between runs: the rope program
  was B0003131 in some runs and B0103131 in others. Name a program by its code (VertexShader::hash, FNV of the
  microcode): the ropes are 4D20D4D40AC2A60F, 653 indices a section. The untextured 2D program computes w before x, y,
  z (gpu::MatrixProgram takes any order since SDK 6a3d9df).
- Rope programs: most rings 4D20D4D40AC2A60F (653 indices a section); the Staples Center AF16804AB89E15AF, skinned
  (bones from c-96, transform c84-c87), 131/463/529 indices; there the 653-index draws are something else.

## Code
- **[game]** sub_25AFA3 is SSE2 integer code (a quantiser loop) that the Xbox CPU cannot run: an unreachable path.
  Its five opcodes are left as traps in the recompiled code; none has fired.

## Timing
- **[console]** A 640x576 mode (refresh 0) is PAL 50 Hz on the Xbox. The runtime's vertical blanks are always 60 Hz.
- **[game]** Creates 640x576 with FullScreen_RefreshRateInHz 0 whatever the PAL 60 flag says, and has no 60 Hz option.
  Game time (float 0x37DE1C) advances 0.02 per frame; it waits on BlockUntilVerticalBlank (from 0x169200, 0xCAC60).
  Real-time counters: 0x39D2C8, 0x39D778 (ms). Frame counters: 0x2C0C48 (presents), 0x2C05B8 (vertical blanks).

## Windows
- **[game]** Native 16:9: the game has `gWidescreenMode` (APT) and `bWidescreen` in its settings and fills 16:9 when
  the video flags say widescreen.
- **[game]** Right stick punches (Total Punch Control); START pauses (Resume, Instant Replay, Select Controller,
  Settings, HUD, Fight Totals, Throw in the Towel).

## Controls (2026-12-12, kbm-input)
- **[game]** Six controller configurations, CONFIG 1-6 = 0-5. Per port at [0x37FFD0 + 0xD0C + port*4]; 0x165C10(port)
  reads it (career, game mode [0x37FFD0+0xCE4] 4, uses the current profile's +0x3890 instead; profiles from +0xD68,
  0x38EC each). Controls' _SaveConfig calls FEA_SetCurrentProfileConfig (handler 0xB9D10, profile setter 0x161860);
  the corner select screen's d-pad up/down changes it ("CONFIG n"). Even configs move camera-relative, odd
  player-relative.
- **[game]** What the Controls screen shows (controllerconfig.apt, xloc_fe 3700-3719): CONFIG 1/2: right stick Total
  Punch Control, A signature punch, X taunt, B illegal blow, Y clinch, RT block, LT lean/body punch, Black signature,
  White illegal, Start pause. CONFIG 3/4: X left straight, Y right straight, A left hook, B right hook, RT block, right
  stick TPC, LT lean/body, Black signature, White illegal, d-pad up clinch, left taunt, right illegal. CONFIG 5/6: as
  3/4 but RT is PUNCH (with the right stick) and the right stick blocks. The uppercut strings (3705/3706) exist but are
  not shown: X+A is the left uppercut and Y+B the right (0x11C00 below).
- **[game]** Pad to actions: 0x93680 turns analog buttons into bits (threshold 0x20): A 0x100, B 0x200, X 0x400,
  Y 0x800, Black 0x1000, White 0x2000, LT 0x4000, RT 0x8000; START 0x10. 0x11C00(port) decodes punches into the
  action word (input object, 0x58 a port, +0x1C); punch mode [0x360B04] 0 TPC (CONFIG 1/2), 1 (3/4), 2 (5/6). Button
  punches: X 0x02 left straight, Y 0x04 right straight, A 0x08 left hook, B 0x10 right hook, X+A (0x02|0x08) 0x20
  left uppercut, Y+B 0x40 right uppercut.
- **[game]** Stick punches: table 0x2D4B30 (body: 0x2D4C10), a row per punch (angle, width, arc, direction ... its
  bit; +0x1C its "ALT" bit 0x40000-0x1000000, set while the stick sits in a punch's start zone). Angles 0x1000 = 360
  degrees: down 0, right 0x400, up 0x800, left 0xC00. The stick counts from a magnitude of 0x2D (of about 64).
  Straights: a flick up-left / up-right. Hooks: from the side rolling up (left hook from the left over the top).
  Uppercuts: from down rolling round the side to up. Rolled through in 20 ms steps, held 2-3 steps a point.
- **[game]** Haymakers (xloc_gm 563 "HAYMAKER", 12514/12515 tips, 12520 "HAYMAKER!") are a wound-up hook or uppercut;
  a longer wind-up (the left hook started from the right, the uppercuts held down first) gives the right punch, but no
  "HAYMAKER!" string was seen through GetString, so how the game recognises one is not confirmed. Parry: tip 12512;
  not traced.
- **[game]** On-screen keyboard (cafeLib/stdVirKB.apt, _root.gVKB, offline): display() registers localEventHandler
  (code, controllerID, ascii) with gEH; for controller 254 it called realKblocalEventHandler, the real keyboard's path
  (13 done, 8 back, 27 esc, 32 space, else String.fromCharCode(ascii) found in m_arrKeySets: switches key set,
  highlights the key, append() unless m_strKeyMask/m_bMaskInclude refuse it; a profile's name refuses small letters
  and space, 7 characters). main's gEH.submitKeyEvent passes only (code, id), so letters could never arrive that way.
  Natives return LoadVars-style replies: FE_GetAutoSaveFlag (0x9FC80) names its value "iFlag" (0x2EBF2C) through
  0xDD0E0 (thiscall: reply, name, pointer to the value).

## Mouse in the menus (2026-12-12, mouse-hover)
- **[game]** APT keeps Flash's mouse (the PC build's): pointer at player+0x1274/+0x1278 (player [0x394CD0]; _xmouse
  member 0x15, _ymouse 0x16), mouse words in the input queue 0x1BA6B0 (thiscall on the player; type 0 = x<<17 | y<<2;
  key code 0 = the button, kind 0 down, 1 up, handled by 0x1D4040), roll overs from 0x1D39B0, all behind flags
  0x394D14/15 (settings bytes +0x4C/+0x4D, set up by 0x19FF00) that this build leaves off. Turned on it stalls in
  0x1BE450 (a 64-slot clip list, full, loops for ever), and stdMenu rows' onRollOver does nothing unless
  _parent.m_bExpandDown, so it stays off; menu_hover.cpp asks hitTest instead.
- **[game]** MovieClip.hitTest is 0x1C77F0 (`this` its first stack word on entry); 0x1C6AB0 gives the bounds with the
  clip's own matrix only, so hitTest(x, y) takes the point in the parent's space. Display object: +0x04 type (& 0x3F,
  clips 0x0C-0x13), +0x10 matrix (a b c d tx ty floats, pixels), +0x48 display data whose float +0x2C is _visible
  (getter 0x1CA0CE; none is shown), +0x4C parent, +0x50 instance (+0x24: the display list, children linked by +0x58).
  Movie clip members by id (0x1DAED0, cases 0x1CB2CC/0x1CB204) follow Flash's property order + 1 (_visible 8).
- **[game]** 0x19EDF0 (cdecl: name, result buffer, path, count, string arguments) calls ActionScript by name and
  writes the result as text; paths resolve object variables too (_root.gFM, panel.m_localFM). cafeLib: gFM
  getSelectedItem ("_level0.m_mainMenu.menuItem0"), selectItemByName; stdPopup keeps m_nSelectedButton itself (its
  FM moved only by its UP/DOWN handler); CfeItemScroller (settings lists) keeps rows in m_localFM, getSelectedIndex,
  getItemCount, m_refScrollbar.

## Menus for online play (2026-12-13, online-menus)
- **[game]** The title screen's own menu is `m_mainMenu` (screensfe_mainmenu.apt, initGUI 0x311C7), a cafeLib stdMenu:
  `show(arrTitles, title)` fills up to MAX_ITEMS = 9 pre-placed rows menuItem0-8 / txtItem0-8 (text through main.apt's
  `ltxt(id)`, which returns any string it has no translation for, so plain text works), adds each row to the focus
  manager `m_refFM` (initGUI sets it to `_root.gFM` after `gFM.clearAllItems()`), and a non-empty title makes it a
  drop-down submenu (the title row moves up, `m_bExpandDown`). Rows: `menuItemN.setOnInput(func, INPUTCODE.CROSS)`
  (stored as m_handledInputs["KEY_" + code], called with no arguments, then `_parent.menuItemSelected` plays
  "confirm"), `enable()`, `disable()`; `gFM.selectItem(row, 1)` highlights one.
- **[game]** The focus manager (main.apt ClassFocusManager 0x534D) keeps `m_selectedItemIdx` and has
  getSelectedIndex(), getSelectedItem(), selectItemByIndex(), clearAllItems(), addItem(). A shared row callback can
  ask `gFM.getSelectedIndex()` which row was chosen.
- **[game]** Other screens build on the same parts: gamemodes (m_mainMenu / m_targetMenu submenus), settings
  (stdCntrl rows with values), txtSpsht/imgSpsht/bufSpsht (spreadsheet lists, not yet read). Extracted movies:
  E:\recompile\fn2-feapt (x\<archive>.big\<name>.apt + .const), disassembled with tools/apt/aptdis.py.
- **Plan:** online menus as m_mainMenu submenus: a native callGF("FN2_MENU") gives the rows and title, injected
  bytecode (menus.cpp's way: a dead function rewritten, unused constants renamed) shows them with one shared row
  callback that sends callGF("FN2_PICK") the selected index. More than 9 rows: pages with a MORE row. Text entry
  stays a popup (or the on-screen keyboard).

## Sound effects (2026-12-20, XBE_DSOUND_FX_LOG, XBE_FILES_LOG)
- The DSP image (IDirectSound_DownloadEffectsImage from memory, 13 effects; mix bin n at X 0x1400 + n*0x20):
  0 I3DL2 reverb (state 0x8A8, scratch 0x5CC60) reading FXSEND_0 (bin 11); 1 and 8 mixers (8 inputs at 0x3FFED0);
  2-5 gain stages on XTLK bins 6-9 (offset 0x20 gain: 1.0, ramped to 0.8 over 8 steps at every fight's start, the same
  at every venue); 6 crosstalk on 2-5's outputs; 7 and 9-12 small effects (code 0x1F0, scratch 0xA00) on FXSEND_15-19
  (bins 26-30). The title never writes effect memory (no GetEffectData or CommitEffectData; descriptor segments stay
  zero).
- Voices: every hardware voice (1ch 48 kHz) has bins 0-5, 11, 12; bin 11 from -1100 to -4200 mB, 12 always -10000.
  Nothing reaches bins 6-10 or 13-30 through boot, menus, an entrance, five rounds and the corner. So the I3DL2 reverb
  is the only DSP effect heard. SetI3DL2Listener is the same preset at Staples and County Fairgrounds (room -1000,
  decay 1.19 s). SetFilter always mode 1, open. No SetI3DL2Source.
- EA's own mix: a 6ch 44.1 kHz buffer (bins 0-5 at 0 dB) from 3.6 s on, loud through menus and fights: the SND
  library's software mixer.
- Venue `audio/AEMS/<venue>.fx` (same bytes on the PS2): EA SND FX graph, records of 4 or 8 bytes by type (sizes at
  0x35D340), big-endian fields, built by 0x23CC40 (types by the jump table at 0x23D04F): 4 band filter (+4 low Hz,
  +6 high Hz: 400-10000 or 400-9000), 6 gain (+2 / 256), 7 allpass (+2 coefficient source, +4 delay ms: 20-220 ms,
  ctor 0x240DDA, process 0x240D1A), 9 sum; byte 1 wires outputs; edge list after. Loaded by 0x236356 -> 0x23D13C
  as the fight loads. It runs on the CPU in the recompiled code: in a Staples fight the allpasses ran ~1300 times a
  second and the last gain (0.398) put out -27 to -50 dBFS. Nothing to add for it.
- PS2 (SNDDRV.IRX): the same graph on the IOP (EA "mix" library), and libsd's SetEffectAttr (import 23) from a
  config struct (mode, delay, feedback bytes); the SPU2 reverb mode the game picks is not decoded yet.
  The IOP side (2026-12-20): 0x86F0 (each tick, a0 = the state the EE sends) calls 0x8280, which compares the state's
  +16 mode, +17 delay, +18 feedback bytes with its copy (0x10E88) and, on a change, calls SetEffectAttr for core 0
  and core 1 (mode +16, depth 0, delay, feedback); +20 and +22 are the core 0 and core 1 effect volume (EVOL L and R,
  SetParam 0x0B80/0x0B81, 0x0C80/0x0C81), ramped 2048 a tick toward the target. Where the EE fills that state
  (which mode, what volume, per venue) is not found yet: no EE code stores those offsets as one struct.
- Loudness (BS.1770, 2026-12-20): the nine music.big songs are -8.9 to -11.7 LUFS (mean -10.6), every one peaking at
  0 dBFS; the intro.big entrance cuts about -8.7 LUFS.

