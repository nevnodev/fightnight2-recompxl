# Fight Night Round 2 recomp - progress log

Newest first. Each entry: date, what changed, what was learned, what's next.

## Status
- Milestone: 3 - the whole game plays on Windows: Play Now, Career (sparring, fights, results saved), Create Champ,
  My Gym, My Corner; no traps seen headless or on GPU-VM
- XDK: 5849 QFE 1 (D3D8 not LTCG), 130 of 278 functions, 10 of 13 data from the scan; 2 more by hand
- Push buffers: none recorded (no RunPushBuffer/CreatePushBuffer, Ghidra scan); EAGL's BeginPush/EndPush at 9 sites,
  decoded by the runtime
- Smoke: `scripts/smoke.sh` (scripts/pad/fight.txt) SMOKE OK
- Keyboard and mouse (kbm-input): punch keys by controller config, mouse punching by speed or position, PC typing on
  the on-screen keyboard; number pad punches, Right Ctrl block, Space haymakers; haymakers and the
  owner's comma key not confirmed; menus: a mouse pointer highlights the row under it (mouse-hover branch)
- GitHub: hk21x/fightnight2-recomp (private), main pushed; SDK on fork branch fn2-hold-aspect f54de77 (fork main
  5af29c1 + FN2's runtime changes), to gate before fork main
- Windows: 8303063 on GPU-VM (Arc, 1920x800, fps_cap 240): 40 minutes of every mode, smooth motion 170-210 fps in play;
  no sound there (no audio device). `\\192.168.1.229\Testing\fightnight2-test-8303063` ready for Harry
- PAL 50 Hz: vblank_hz = 50, game time at real speed
- Open: skin flicker with smooth motion on Harry's AMD card: fixed (c3c33bb, Harry 2026-11-25: bodies pose at the steps); video memory kept after textures are
  freed (1.07 GB after 40 min), the gym drills' instruction popups held at 16:9

## Log

### 2026-12-19 - The arena reverb on punches and fight sounds (I3DL2 in the SDK mixer)
- What the console did (logged with XBE_DSOUND_FX_LOG in fights, then XBE_FILES_LOG): EA's DSP image (13 effects)
  runs an I3DL2 room reverb. The game sets it with IDirectSound_SetI3DL2Listener as a fight starts (room -1000,
  roomHF -237, decay 1.19 s, HF ratio 0.79, reflections -1214 at 13 ms, reverb 300 at 30 ms, diffusion 50, density
  100, HF reference 5000; the same at Staples and County Fairgrounds) and sends each mono 48 kHz voice to mix bin 11
  (FXSEND_0) at its own level, -1100 to -4200 mB; bin 12 stays off, no SetI3DL2Source. SetFilter is always mode 1 with
  an open filter. Effects 2-5 offset 0x20 ramp 1.0 to 0.8 at the listener set (not modelled).
- Per venue: the venue's `audio/AEMS/<venue>.fx` (byte-identical on PS2 and Xbox; the Xbox opens it as the fight
  loads) is EA's sound graph: per group gains and filter corners (10000 Hz at Staples, 9000 at the Fairgrounds). It
  reaches DirectSound as the voices' levels and sends, which the mixer already took; only the reverb was missing.
- SDK: `runtime/xdk/i3dl2_reverb.h`, an I3DL2 reverb (RoomHF shelf, predelay, early taps, allpass diffusion into an
  8-line FDN with per-line HF damping, late energy normalised per setting); dsound.cpp feeds it each voice's level in
  `GameInfo::reverb_send` (default -1, off: other games unchanged), scaled by `GameInfo::reverb_level`.
  XBE_DSOUND_REVERB=0 leaves it out. Offline: an impulse decays 60 dB in 1.2 s. In a fight the send sits 7-13 dB
  under the dry mix.
- FN2: reverb_send 11, the `console_reverb` setting ("Arena reverb": off, as on the Xbox, +6 dB, +12 dB).
- Next: NevEd's ears against the PS2; the effects 2-5 gain if it turns out to be the reverb's return.

### 2026-12-19 - Custom tracks change while the game runs; My Corner > CUSTOM TRACKS
- sdk disc layer (345039a): Compose/SetPiece/Watch: music.big and intro.big are built from pieces at fixed places
  (the game reads their tables once, at 3.5 s), so a song is swapped later without the game noticing; a read at a
  place's start puts in the waiting song, so the one playing finishes first. Banks swap with Disc::Replace.
- custom_tracks: 0 the game's songs, 1 custom songs only (repeated to fill the nine places), 2 both; switched-off
  songs in `custom tracks off.txt`; a server's songs and leaving it refresh the places at once.
- custom_tracks_screen.cpp: My Corner (mycorner.apt 134832) gets a fourth row, CUSTOM TRACKS: menuarray made by
  InitArray with "$FN2CT" (a Trace constant renamed), menuItem3.setOnInput(CROSS, callGF2) in the DEMO_VERSION block,
  callGF2's body callGF("FN2_CUSTOMTRAX"); goEATrax(). The EA TRAX screen opens in our mode: FEA_LoadTrax's adders
  (0xC9280 numbers, 0x9E9D0 bools) and the song names (0x17EB50 from 0xC942B, empty artist) give our rows; FEA_SaveTrax
  (0xC8EF0) is ours; FEA_PlayTrax skipped. Playstyle choice 0 (item 115) is OFF.
- PC Settings' bAutosave row is SHOW FRAMES A SECOND again (classic loading moved to the CUSTOM TRACKS screen).
- Checked on Windows: the row, the screen (own songs, switches), saves "1,1,0,1,1" -> still tippin off, Survival
  moved to the first place and JaeP the game's again; "0,1,0,1,1" -> mode 0, the last place the game's own.
- Open: My Corner's fourth row has no torn-paper strip behind it (the clip has three); the screen's title still
  reads EA TRAX and its X PLAY MUSIC does nothing.

### 2026-12-19 - Classic loading screens (classic_loading: off, 10, 20 or 30 s)
- src/game/classic_loading.cpp: the loading screen's Apt_LoadGame (0xB90C0) sets the front end's state [0x364A38] to 2;
  the front end's frame (0xCC3DB) then starts the load with 0xCC050. While the hold lasts that returns at once, so
  the screen stays up and its loop plays. ClassicLoadingOverride(seconds) is there for a server's sessions (not wired
  to the online menus yet); FN2_CLASSIC_LOADING=<s> for tests.
- Checked: FN2_CLASSIC_LOADING=15, Play Now: the HOPKINS VS WRIGHT loading screen stayed up, the recorded mix matches
  the custom still tippin.load1 loop (0.98-1.00) through the hold, then the fight loaded and played.
- The server's switch (as rollback's): SERVER SETTINGS has CLASSIC LOADING (players' own, 10, 20, 30 s), SET_SERVER's
  byte after rollback's; the server keeps it (meta classic_loading), sends it at the end of INFO3_R and in PEER after
  the flags byte, and both games hold that long (ClassicLoadingOverride), the player's own setting otherwise; reset
  for LAN and when a session ends. server/test_server.py covers it (ALL OK); not yet tried between two games.
- Fix (NevEd: the loading screens were silent): the custom loops played 48 dB too quiet (mix RMS 0.0004 against
  0.05-0.07 for the game's own). EA-XA's 4-bit nibble weighs 2^(12 - shift) (the whole sum >> 8, as vgmstream), not
  2^(20 - shift): the encoder picked shift 12 for nearly every frame, the disc's banks use 1 to 9. Fixed: the custom
  loop now measures 0.06-0.08 in the mix through the hold (correlation 0.97-1.00), decodes at 38.9 dB SNR.
- Custom tracks now decode with dr_mp3/dr_flac/dr_wav (src/third_party) on every platform, and the work sits on
  online-menus (branch custom-tracks-online).

### 2026-12-19 - Custom tracks: the player's own songs in menus, loading screens and ring entrances
- src/game/custom_tracks.cpp: songs in a "custom tracks" folder beside the exe (Song.mp3, Song.load1/.load2.mp3,
  optional Song.entrance.mp3; .flac and .wav too) take the places of the game's nine (Fabolous, JaeP, YungWun, ...
  first: those with two loading loops). Before boot (GameInfo::loaded) music.big and intro.big are rebuilt in memory
  with the song as an EA SCHl stream (EA-XA v2's uncompressed 0xEE frames, the original entry's PT header with count
  and rate changed) and <Song>1/2.bnk with the loop in 4-bit EA-XA frames; served through kernel::Disc::Replace (SDK).
- Music memory: banks load into MEMCLASS_MUSIC, 0x4B000 bytes (0x14A962); a 6.8 s 48 kHz loop (348 KB) failed to load
  (0x149E10 returned 0). 0x230D40/0x230EA0 hooks make the pool as big as the biggest loop needs (448 KB here).
- The now-playing box (0x17EB50: artist, title, album) shows the file name ("Artist - Title" splits) and CUSTOM TRACK.
- MP3 gapless: Media Foundation gives the Info frame and 528 samples less; the song starts at 1152 + LAME delay + 1
  and runs frames*1152 - delay - padding (Reaper LAME exports: first sound at 1729).
- Checked (XBE_DSOUND_DUMP, the mix as heard, matched against FN2_CUSTOM_TRACKS_DUMP's decodes): the title plays the
  custom song sample for sample (correlation 0.99-1.00); the loading screen loads and starts the custom bank, which
  decodes back to the loop at 37 dB; the walk-in streams the custom entrance from intro.big (with the song forced; Play
  Now picks entrance songs at random). PC loads last about 1 s, so the loop is barely heard (classic loading screens).
- Next: Mac decoding (dr_libs or AudioToolbox), folder installs (no disc image), the EA Trax list's names.
### 2026-12-19 - Rollback netcode: a five-minute two-copy fight stays identical (host layers rewound with memory)

What changed (FN2_NET_ROLLBACK=1 only; lockstep is untouched):
- Each saved frame now also keeps the host-side state that sits beside guest memory, and a rewind puts it back:
  the D3D HLE's state (`d3d::SaveHostState`), DSOUND's voices and pending callbacks (`dsound::SaveHostState`),
  open files' positions, events'/semaphores'/mutants' dispatcher state, and the handle table with its next number.
- Pages committed or freed mid-fight are tracked (`mem::g_on_commit`); held worker threads' registers are restored.
- A frame is only saved once every worker thread waits where it did at the previous save (brief re-holds), so a
  rewind is never refused because a thread was caught mid-task.

Evidence (rbduo.ps1, two copies on this PC, 50 ms added lag, FN2_NET_RB_FROM=30, random pads):
- Before: stayed identical to frame ~2700, then the sound engine locked up; with sound rewound, to ~3430, then a
  refused rewind; with canonical saves, to ~3000, then the audio streamer's error (0x14C460) hang screen.
- Now: 300 s, frames ~5900, hundreds of rewinds (2 to 9 frames, 5 to 45 ms), no desync, no stream error, no stall.
  The cause of the streamer error was files opened and closed inside a rewound window (the handle table).

Then at 120 ms lag (replays of up to 13 frames) one side parted after about 4 minutes. Every-frame traces on both
copies (FN2_NET_TRACE=2, new) showed why: a replay skipped drawing (0x37C901), and what that skips also draws from
the shared random streams (a knockdown's effects, 274 draws by 0x11ADBB), so a replay over such a moment parted the
sides. Replays now draw normally (the old skip is FN2_NET_RB_FAST). Vertical blanks are also held off from each save
point to its release, so the title's blank callback never writes memory mid-rewind.
Result at 120 ms: a 300 s run (frame ~4000) with no desync. Drawn replays cost speed (this PC runs both copies at
about 12 frames a second, so the waits are long here); a real two-PC test is the next step.

### 2026-12-19 - Rollback netcode: a rewind that works (worker threads held at their waits, undo logs every frame)
- NevEd: keep going on rollback. New approach, after the three failed ones below.
- Who writes what (src/game/rbwho.cpp, FN2_RB_WHO=1): every guest page made read-only for 2 fight frames; each write
  faults once and is put down to its thread and the guest function (the nearest X86FuncMappings entry of the faulting
  host address), then the page opens for one instruction (trap flag) and closes again. Found: the sound engine
  (code 0x22D000-0x245000) runs on its own thread and from the game thread; only 9 pages are written by both the game
  thread and another thread in a frame; worker threads (guest 14, 2C, 30) run game code on the game's heap.
  The host now tells such a tool before it reads a file into guest memory (sdk: mem::g_host_writes), as a read into a
  protected page fails (host error 998) instead of faulting: that crashed the streaming thread at first.
- Attempt 4, rewind only what the game thread writes outside the sound engine (FN2_RB_TEST2): the worker threads crash
  at once (they read game data that was put back under them; pointers into a heap whose other half moved on).
- Attempt 5, hold everything (sdk: kernel::HoldOthers/ReleaseOthers; each guest thread marks when it is inside a
  kernel wait, delay or yield, with its esp and return address; held threads stop at the SuspendPoint before they
  leave it): at the save and again at the rewind, every other guest thread is held at a wait; in every cycle they were
  at the same 5 waits both times (18, 24 at 0x24A640; 2C, 30 at 0x24A692; 1C at 0x24AA73), so all of the guest's
  memory goes back together, theirs too; only pages host threads write (GPU, audio mixer) stay. FN2_RB_HOLD=1.
  Result: 10 of 10 rewinds replayed 8 frames with no crash or hang. After the replay 3-6 small spots differ and do not
  grow: 0x39A060.. (frame timing from the clock counter, profiling floats), 0x368B0C (a timer), 0x3C2BB0.. and
  0x83C93D84 (the renderer's double/triple buffer rotation, the GPU is not rewound), sometimes sound mixing values.
  The fight's own pages match.
- Saving every frame (src/game/rbring.cpp, FN2_RB_RING=1): pages kept read-only; the first write in a frame logs the
  page's old contents, then opens it; at each frame start (others held) the frame's log closes and its pages close
  again. A rewind applies the logs newest first. Cost: about 570 pages a frame, hold and close 0.7-1.6 ms a frame.
  Checked against a full copy: after undoing 8 frames the memory equals the copy at F but 1-2 words in 0x2C0000,
  a page a host thread writes (left alone by design).
- The frame: a task scheduler (0x14C920 > 0x14C730, run from an APC: 0x24A8BC > 0x249150 > 0x169770 > 0x168620)
  runs the fight task 0x14C670 (the pad update 0x935A0, two a drawn frame) and the draw task 0x10C390 (> the present
  0x218960). The draw task has the game's own skip: byte 0x37C901 set, its next run clears it and returns.
- Replay without drawing (FN2_RB_FAST=1, 0x37C901 set before each replayed draw): the game's own part of 8 replayed
  frames is 6-7 ms (0.8 ms a frame); drawn, 70-900 ms. The fight's state (netplay.cpp's StateHash: random streams,
  twister, game time, both boxers' 0x138 bytes, plus all of the match object 0x37FFD0) is the SAME as the first run at
  every replayed frame, drawn or not, in every cycle (5 of 5, 8 frames each). What differs without drawing is the
  draw's own memory, which the next drawn frame rebuilds.
- So a rollback costs about 1.3 ms a frame to save, and for 8 frames back about 3 ms to undo and 7 ms to replay.
- Next: in the net game, play on with a guess of the other player's pad (the last one) and no input delay; when the
  real pad for an earlier frame differs from the guess, undo to that frame and replay to now, not drawn.

### 2026-12-19 - Backups: the launcher's backups folder, server backups; updates optional
- NevEd: updates optional, a backups folder that holds them all (deletable whole), server backups; GitHub later.
- Launcher (sdk): before an update replaces the game, play\hdd*, root .toml files, servers.txt, save_folder.txt,
  device_id.txt and the save_folder.txt folder are copied into <short>\backups\<date> (before <version>). New
  launcher.json "check_updates" (default on; a fresh install still checks: it needs the feed's package) and Look now.
  Updates were already never automatic (Update / Later). Tested: update to 2026.12.19c made backups\2026-12-19 0509;
  with checks off the log says so and nothing is fetched.
- Server: fn2_backup.py + fn2-backup.timer (daily 04:30 UTC): accounts.db via sqlite's backup API, invites, pages,
  key, /etc settings into /var/backups/fn2-server, 14 kept. Live: first backup made, its accounts match the live db.
- Feed 2026.12.19c live (this launcher); friends zip remade.
- Later (NevEd): after the next release, the launcher takes updates from GitHub releases (it already can: a release
  launcher with no FightNight2-updates.txt uses GitHub's latest release).

### 2026-12-19 - Open-ended builds: launcher updates from the server, server pages, save_folder.txt
- NevEd: builds for friends should take whatever is added to the server later without new copies by hand.
- Launcher (sdk 8fd30ba, branch update-feed): FightNight2-updates.txt beside it names a web folder and a public key;
  at start it fetches latest.json + .sig, checks the signature (Monocypher EdDSA), offers a new launcher (by its
  SHA-256) and a new package (by package.stamp), downloads only what the signed list names. feed_sign.py signs
  (pure Python; checked against Monocypher with a tampered copy refused). The signing key is outside the repo.
- Server: HTTP file server on the same port number (TCP) from <state>/www (tested: range requests, paths outside it
  404); PAGE 0x24 -> PAGE_R 0x25, fn2_pages.py: built-in @start (update offer when the game's package.stamp differs
  from the feed's), MORE (pages.json rows + ONLINE NOW), and pages.json for the owner. INFO3_R flag 64. test_server.py
  ALL OK (pages OK).
- Game: MORE row on the server menu when flag 64; @start asked after sign-in (empty: straight to the menu); row kinds
  page, type a line, copy, back, yes/no, update (starts ..\..\*Launcher.exe and quits), message; unknown kinds show
  their say. NEED_UPDATE now offers UPDATE. Server replies up to 1500 bytes (was 512).
- save_folder.txt (sdk runtime app/save_folder.cpp): a path there is used as the emulated hard disk; missing folder
  asks (this PC's saves this time, or quit); empty folder offers this PC's saves copied in; in-use.txt names the
  computer. A template with instructions is written the first time.
- Evidence: one copy against a local server: update offer at sign-in, LATER, MORE, NEWS, back, a typed line answered,
  ONLINE NOW, UPDATE with no launcher said so. save_folder.txt: an empty folder got 13 files copied, in-use.txt
  written; Q:\nope asked and fell back.
- Live: server updated (pages, files on TCP 41960, ufw opened); feed 2026.12.19b published (package f89861c2,
  launcher 64e76c39). End to end, a fresh folder with only the launcher and FightNight2-updates.txt: the launcher
  replaced itself from the feed (--update-launcher), installed the game from the feed in 72 s (download 3 s, code
  build 65 s), took the next feed version and rebuilt (69 s), then said up to date; the built game ran.
- Launcher --headless [--game PATH] [--update-launcher] (sdk) for these tests.
- Friends folder: E:\recompile\fn2-friends-2026-12-19 (launcher, FightNight2-updates.txt, README.txt).

### 2026-12-19 - Smooth motion in the menus: a setting to try (smooth_menus, off)
- The in-between frames (sdk gpu/interp.cpp) already blend at any point between steps, by the time since the step was
  presented, up to the frame cap; this game turns them on in a fight only (SmoothNow). New setting smooth_menus
  (Settings: "Smooth motion in the menus", or FN2_SMOOTH_MENUS=1) turns them on in the front end too.
- Evidence (test copy, minimized, so no frames past one a step): menus at 50 steps a second, every step matched and
  blended (500 of 500 in 10 s), skinned draws matched (623 unmatched of 26,677), no camera-cut holds; off, no
  in-between frames in the menus. Not judged by eye: the copy runs minimized while NevEd is away.
- Next: NevEd tries it with a frame cap of 100 or more (the title's boxers, panel slides, the pointer).

### 2026-12-19 - Private fights: off the join list, joined by their code
- Server: HOST may end with a flags byte after the rules (1: private); a private lobby is never in LIST, and JOIN
  by its four-letter code works as before. Older games send no byte (public). test_server.py: a private fight is
  hosted, the join list is empty, the code joins it (ALL OK).
- Game: the server menu has HOST A FIGHT, HOST PRIVATE, JOIN A FIGHT, JOIN BY CODE. HOST PRIVATE opens the rules
  screen like HOST and the reader says the code letter by letter once the server gives it; it is copied to the
  clipboard for pasting into a message. JOIN BY CODE opens the on-screen keyboard for the four letters (lower case
  is taken).
- Evidence: two copies against a local nickname-only server: HostTest hosted privately (code YRDE said and copied),
  JoinTest's JOIN A FIGHT said no fights are waiting, JOIN BY CODE with "yrde" joined; both went from the rules
  screen / title to the corner select, rules said on both.
- Next: the live server update (passwords required), then smooth 60.

### 2026-12-19 - The host waits on the fight rules screen; A there no longer leaves it
- NevEd: A or Enter on the host's rules screen took you back out of it; it should play the not-allowed sound, and
  the rules screen is where the host waits for someone to join.
- A on the Settings screen is its ADVANCE (CROSS): confirm, _SaveSettings, back. On the rules screen it now plays
  "error" and the handler ends (settings.apt 0x8FA8, menus.cpp kLanRules). Hosting (LAN or the server) starts as the
  screen comes up, said by the reader ("Hosting on the LAN. Waiting for a player to join.", or the server's join
  list once it answers); every 5 frames the screen's own _SaveSettings is called, its values kept as the rules a
  joiner gets (nothing saved). A join takes the host from the screen to Play Now's controller select (Hard Hits':
  its own), as goPlayNow does on the title. B asks the game's own "undo all changes" question; YES goes back and
  ends the hosting ("LAN play cancelled.").
- Evidence: one copy: A three times gave PlayFeSfx error and the screen stayed; B, YES gave "LAN play cancelled.".
  Two copies (fn2-online-b beside the first: the disc image and compiler hard-linked): host on the rules screen,
  the other joined; both went to the corner select with the same epochs (the epoch-start "desync" is the known pads
  block difference).
- Next: private fights.

### 2026-12-19 - Rollback netcode: whole-memory rewind fails on the sound and streaming threads (3 attempts, stopped)
- Goal (NevEd): rollback netcode in place of lockstep's input delay. Plan: rewind the game's memory to an old frame,
  run the frames again with the corrected inputs, render and sound held off.
- Survey (src/game/rollback.cpp, FN2_RB_SURVEY=1, a Play Now fight): a copy of every guest page (17,077 pages, 67 MB)
  takes 18 ms; one fight frame changes 200-240 pages (about 1 MB); in 60 ms with the game thread waiting, other
  threads change about 60 pages, 45 of them also written by the frame (game globals 0x2C0000, 0x35C000, 0x39D000,
  0x3A1000 and the 0x82E..-0x83B.. heap, sound and streaming). The fight's pad update (0x935A0 in this build) runs at
  the same host stack pointer and guest esp every frame, so a rewind can continue from the hook with memory and
  registers put back.
- Test (FN2_RB_TEST=1): the clock counts frames (two ticks each, as in a net game); at frame F every page is saved
  with the registers, 8 frames run with a hash of every page kept, then the state is put back and frames F+1..F+8
  run again and are compared. Putting back takes 8 ms. Three ways, all failed:
  1. every changed page except the pages other threads were seen writing: 29 pages differ from F+1 on, then the
     game thread loops forever in the sound engine's timed calls (0x234010 > 0x2363AE > 0x22F110);
  2. word by word, leaving out the words other threads were seen writing (41,000 words, 3 probes): the game thread
     waits forever on a critical section in the sound engine (0x2352F3 > 0x24A61D): its lock words were put back
     while the host kept the waiters;
  3. as 2, and every lock and event left alone (found by the dispatcher header's wait list pointing at itself;
     32 of them): all 8 frames replay, but 27 pages differ at F+1 and 77 at F+8, and the streaming threads (guest
     threads 24 and 2C, as in the 2026-12-12 resync) crash on an access violation.
- Why: the sound engine and the streaming threads share queues and heaps with the game thread; a rewind puts back
  the game thread's side of them while the other threads keep theirs. The same wall as the 2026-12-12 resync.
- Per the three-attempt rule this stops here. Ideas for later: keep the sound and streaming code outside the rewind
  (their heap blocks found from their allocation calls, never put back, and their calls dropped while frames are run
  again), or save and restore only the fight's own objects (the two boxers, the match object 0x37FFD0, the random
  streams), which needs the fight's object graph mapped.
- Also: a boot watchdog (src/game/watchdog.cpp): no frame 6 s after the start logs every thread's stack. It found
  why my test copy stopped at boot tonight: the test script had built with the other Visual Studio (Insiders),
  which reconfigured the build as Debug; SDL's debug assertion on SDL_PumpEvents off the main thread then waited on
  a hidden message box. Rebuilt as Release with the Professional tools.
- Next: the host rules screen (A or Enter must not leave it), private fights, the live server, smooth 60.

### 2026-12-19 - The online menus type on the game's own on-screen keyboard (branch online-menus)
- Why: NevEd wants every place you type to work like the game's typing screens (the d-pad over the keys, A to
  press one), not our up/down letter cycling.
- What changed: an entry (server address, email, nickname, FN code, password, emailed code, server name and welcome,
  fight code) loads cafeLib/stdVirKB.swf into `_root.virKB` on the title (createEmptyMovieClip + loadMovie, as the
  game's screens do), then close(), init(), display("", value, prompt). A patch of init()'s
  `_root.gVKB.initVirKB()` (a call on nothing) to `m_refGblKeyEvent = gEH` gives it the pad. PC characters go in
  through its append()/back()/done()/esc() (its key handler only finds the keys a profile name may use); any
  printable character, Ctrl+V pastes. A password shows a star per character (picked keys are swapped for stars,
  the characters kept natively). B (its TRIANGLE) or Escape cancels; START, Enter or its DONE key gives OK. Strings
  passed from native compare as strings in APT, so setConstraints is not used (init's numeric 255s stay); the
  longest is kept natively. The reader's pending texts are dropped while it loads and for its first draw
  (MenuDropPending); the entry says its prompt, its value, and the first time how to use it. If the keyboard never
  loads, the old popups are the fallback.
- Evidence: test copy runs (reader silenced, taps from FN2_PAD_FILE): address typed and contacted the local server;
  saved email shown and kept; wrong password refused; d-pad moved over keys (keyboardnav), A pressed them, B and
  Escape cancelled back to the server menu.
- Next: NevEd's playtest; private fights.

### 2026-12-14 - NETPLAY moves to GAME MODES; the sixth title row is QUIT GAME (branch online-menus)
- Why: NevEd wants the title close to stock. A seventh title row was ruled out: the title's m_mnMenu has six placed
  tapes (menuItem0-5) and six text fields, with MAX_ITEMS 6 and per-row positions (m_itemY_0..5, m_textY_0..5) in its
  own movie; a runtime copy (duplicateMovieClip) would also need a new EditText, which cannot be copied.
- What changed: GAME MODES (gamemodes.apt, 135136 bytes) uses cafeLib's nine-row menu; its rows are the Menu
  Editor clip's load script. 24 bytes at 0x20DA1 now build m_arrItems by InitArray with a fourth ID, `$FN2NET`
  (a PushString whose operand points at a string of ours, relative to the file), shown as NETPLAY. A there: B is held
  for the player (the screen's own way back), and at the title goPlayOnline opens the NETPLAY menu; its BACK
  (or B) returns to GAME MODES (goGameModes). The title's sixth row reads QUIT GAME and asks the quit question.
- Fixes found on the way: a row's A left `g_chosen` set, which ate the next goPlayOnline (cleared when the title rows
  come back); B on a question popup opened by A did nothing (the popup takes no B of its own): our tick now answers
  its second button, and the game's own B after it is swallowed; the reader repeats a question asked again.
- Evidence: copy A with the pad file: GAME MODES shows NETPLAY under MY GYM (screenshot); NETPLAY, ONLINE, the
  server, sign-in and the welcome read, then B three times back to GAME MODES; QUIT GAME asks, B says NO, from a
  fresh start and after a NETPLAY round trip.
- Next: NevEd tries it with NVDA and a controller.

### 2026-12-13 - Online menus are real game menus (branch online-menus)
- What changed: the title movie's dead `callGF2` (0x30FE0, 224 bytes) is rewritten to show rows of ours in the
  title's own stdMenu (`m_mainMenu`): nine debug-trace constants pointed at `$FN2M0..8`, the count and the row to
  highlight passed in. The sixth title row is NETPLAY: NETPLAY (ONLINE, LAN PLAY), LAN PLAY (host, join), the
  servers, ONLINE (host, join, admin), ADMIN, the fights, the players and a player's actions are real menus; lists
  show four items a page with MORE and BACK. QUIT stays on B (the menu draws six rows).
- Evidence: on a copy against the local test server, every menu drawn on the title's tapes with the game's highlight
  and sounds; A, B and BACK; six hosted test fights paged 1-4 and 5-6 with their rules read; a new FN code shown and
  copied from a player's actions; back keeps the row that was picked. Strings passed in from native code crashed
  `split` and the menu's text lookups (sub_1A3280), hence the movie's own constants.
- Next: NevEd tries it with NVDA and a controller (E:\recompile\fn2-menus-play); then text entry screens
  (addresses, codes, names) stay popups unless they need more.

### 2026-12-13 - Online accounts: email, nickname, FN code; encrypted server messages (protocol 3)
- Server: `server/fn2_accounts.py` (SQLite, keyed hashes of FN codes and login passes, mail by SMTP or the log, word
  filter `blocked_names.txt`, limits: a registration per address per 5 h, a code email per address per 20 min, a lock
  after 8 wrong codes), `fn2-account` for the owner (list, new, role, ban, unban, code, remove). Protocol 3 seals each
  message (X25519, keyed BLAKE2b-256, ChaCha20-Poly1305); protocol 2 (invite codes) still served.
- Game: `src/game/crypto.cpp` (Monocypher 4.0.2 in `src/game/monocypher`), netplay INFO3 / sealed messages /
  OnlineAsk, menus popups for the email, a new player's nickname, the FN code (empty: a new code by email); a saved
  login pass signs in at once unless the device ID (`device_id.txt`) or the /16 changed. servers.txt has six columns.
- Evidence: `server/test_server.py` ALL OK; the game's sealing opened by the server's library (same key, same tag);
  two copies against a local server: registered, signed in with the emailed code, hosted and joined (linked
  directly, each said the other's nickname), a restart signed in by itself, a new device ID asked for the code, the
  lost-code popup gave the 20-minute message.
- Next: deploy to the VPS with NevEd's OK, Gmail app password in /etc/fn2-server-mail.env, the owner's admin menu.

### 2026-12-13 - Online play: a server of the player's choosing, invite codes, lobby codes, hole punching, relay
- server/fn2_server.py: one Python file (stdlib only), UDP 41960. A host gets a four-letter code, a joiner sends it,
  the server tells each the other's public and local address; the games call each other directly, else through the
  server, which forwards a paired couple's packets unchanged (relay). Invite codes (per player, `fn2-invite
  new|list|revoke`, file re-read within 5 s); without one a message gets only a refusal no bigger than itself, 10 wrong
  codes ignore an address for 10 min; `--open` / FN2_SERVER_OPEN=1 for a public server. install.sh + systemd unit
  (fn2 user, StateDirectory, hardened), README for anyone running one. Deployed on NevEd's Vultr VPS (Ubuntu 26.10).
- Game (netplay.cpp OnlineInfo/Host/Join/State/Stop; menus.cpp popups): the sixth title row is ONLINE / LAN / QUIT.
  ONLINE lists saved servers (servers.txt beside the game: address, name, invite), adds one by its address (typed on
  the PC keyboard, or the d-pad: up/down pick, right next, left erase; A OK, B cancel), asks for an invite code when
  the server wants one, then HOST (the LAN rules screen, A keeps; the popup then gives the code) or JOIN (the code
  typed). Pairing then runs the LAN hello, so the session is the LAN one. Popups are shown again (close +
  goPlayOnline) as their text changes; typed characters are said. FN2_ONLINE_RELAY=1 tests the relay alone.
- Tested on two copies on this PC against the live server: invite refused/accepted, code RFGH joined and linked
  directly (local address), relay-only run linked through the server (round trip 49 ms, input delay 4-5 frames) and
  played into a fight. Every epoch reports "desync at frame ~6" both ways, as the 2026-12-12 LAN logs did
  (fn2-net-a): not from this change.
- Next: two different networks (NevEd and a friend), a whole fight over the relay, reader wording on the new popups.

### 2026-12-13 - H is the menus' Help key
- Owner's choice: H for Help (Y) in the menus instead of C. Out of a fight H presses Y and C does nothing; in a fight
  C is still the clinch (Y). The keyboard's button pictures in the menus show H on Y's prompts (buttons.cpp: Look
  carries menus, so they are redrawn on entering and leaving a fight); the fight's controls picture keeps C.
- Evidence: real key presses at the main menu with FN2_KEY_PICTURES=1: C nothing, H "HELP. SELECT/CONTINUE...";
  the prompt bar reads ENTER SELECT, H HELP. Saves unchanged.

### 2026-12-13 - The block holds the mouse's guard; out of a fight only the menus' keys act
- Owner's report: blocking with Ctrl and the trackpad pushed up dropped after a moment; F, G and the other fight keys
  did things in the menus.
- Block (punch_input.cpp): while a block key is held (either Ctrl, or on CONFIG 1-4 a key or mouse button bound to RT,
  the right button by default) the mouse's stick stays where it was put: position mode no longer springs back, speed
  mode keeps its last push. The arrows aim the block as the number pad does (up the head, down the body, diagonals
  the parries), the d-pad let go meanwhile, for laptops without a number pad.
- Menus: out of a fight (InFight) a control held only by fight keys is let go (MenuKeysOnly): Enter, Backspace, the
  arrows, Escape, Tab, the mouse buttons, T and C (X and Y: Help) still act, a controller's own buttons are untouched;
  the punch keys, Space and the Ctrls only act in a fight.
- Evidence: blockhold.txt (CONFIG 1): position and speed mode, the stick up then Right Ctrl held 3 s: the game's
  actions keep the stick up for exactly the 3 s (springing back after 70 ms before). Real key presses at the main menu
  (keybd_event): F, U, S, G, E do nothing; Down, Up, Enter, Backspace move, open and go back; C opens Help. mouse.txt
  fight: punches as before. Saves compared after: unchanged.

### 2026-12-13 - Typing: a refused name's popup answers Enter; Load Profile and Profile manager read names
- Owner's report: in Create Champ, typing a name and pressing Enter played the confirm sound but never got back to the
  info screen; Load Profile did not read the profiles' names.
- Cause: the keyboard's done() (cafeLib stdVirKB) plays keyboardselect, and when it refuses the name (fewer letters
  than it needs, or the screen's own check) shows a popup over itself instead of closing. PC typing kept every key
  for the keyboard and the pad at rest, so Enter never reached the popup's OK: stuck. Fixed (typing.cpp, menu_hover.cpp's
  per-frame hook): while the keyboard is open, gStdPopup's _visible is checked each frame; while it is up the keys
  go back to their bindings (Enter A, Escape B) and nothing is typed; when it closes the held key is swallowed. The
  reader now says the popup ("THE MINIMUM NUMBER OF CHARACTERS MUST BE: 1. OK"), whose texts have no string ID.
- Load Profile (screen STORAGE) and Profile manager draw profile names without string IDs, which the reader dropped
  (as it drops song titles). STORAGE: the name drawn twice on opening is the highlighted one, said with the screen
  name; moves say the name reached. Profile manager: a loaded profile's slot name is the row said.
- Evidence: test runs with the saves copied aside (hdd-owner-backup-2026-12-13, put back byte for byte after):
  empty name + Enter shows the popup, A closes it, JOHN + Enter closes the keyboard; "Storage. LOAD PROFILE.
  PROFIL", "PROFILE" on down; "Profile manager. PROFIL", "NEW/LOAD" down, "PROFIL" up. Play Now fight: punches as
  before.
- Next: the owner tries both; which name check refused his name is not known (any refusal now works the same way).

### 2026-12-12 - Mouse hover in the menus (mouse-hover)
- Changed: src/game/menu_hover.cpp (new): out of a fight and out of LAN sessions the mouse moves a pointer (an arrow
  drawn over the game, shown 4 s after it moves; raw counts like the punches, so the Mac's relative mouse works too).
  The clip under it comes from APT's own MovieClip.hitTest, the stage point taken into each clip's parent space
  through its ancestors' matrices, hidden clips skipped. Numbered menus (stdMenu) select the row by name with the
  cursor click; popups (stdPopup) and scrolling lists (settings) are stepped by d-pad presses from controller 1's poll
  (HoverPad, punch_input.cpp), so the game's own handlers keep their counts. A left click stays A (menu_mouse.cpp).
  FN2_MENU_HOVER=0 turns it off. APT's own (switched-off) mouse was tried first: FINDINGS.
- Evidence (scripted pointer sweeps, FN2_INPUT_TRACE): main menu, Game Modes, My Corner, Options and Profile Manager
  rows highlight under the pointer, screenshots match; the reader says each row ("GAME MODES" ...). LAN PLAY / QUIT
  popup: pointing at LAN PLAY moves its highlight there (screenshot), the menu behind stays put. Settings: the
  highlight steps row by row to the pointer and back, read out ("ROUND LENGTH, 1 MINUTE"), not past the list's top or
  bottom, nothing above the list. Point at GAME MODES + A opens Game Modes. A Play Now fight: no hover lines, mouse
  punches as before.
- Next: the owner tries it on his PC; screens with other layouts (Create Champ's editors, the corner select) are left
  to the d-pad.

### 2026-12-12 - v1.2: LAN play, the Mac build, keyboard and mouse (work in progress)

- main fast-forwarded to kbm-input 0712203 (lan-netplay acd69da merged in). The package drops the FN2Access add-on
  (the built-in reader replaced it; a version.dll beside the exe takes the reading over) and now holds
  nvdaControllerClient64.dll, which the built-in reader speaks through.
- Checked on two PC copies of 0712203: LAN PLAY / QUIT, host with the rules screen, join, corner, boxer and venue select
  in step, a fight run 2 minutes in step (waited 0 ms). The drift check's "desync" at each epoch's start is the pads
  block (0x39CE90) alone, a constant difference all fight, as on the Mac and in the PC-Mac test before the merge: a
  per-machine field in it, not a game difference. Next: find that field and leave it out of the hash.

### 2026-12-12 - Haymakers wind up fully; comma by message; EA Extras' tutorial movies play
- Haymakers: the stick recognizer (0x124BB) keeps a wind-up float at the input slot's +0x6C, 0 to 1: how far the stick
  went back from where it came into the punch's zone, against the punch table's +0x10 (0x200, 45 degrees). Space's old
  paths came into the zone from below: 0. New paths (the owner: a direction, down and up) give 1.00 for all four on
  CONFIG 1 and 3, a plain hook 0.00 (the action trace logs it). The left uppercut has to start just left of straight
  down: from down-left the game throws it at once. Space is the only haymaker key; both Ctrls block (a1d6a56).
  The owner had tried My Gym's haymaker drill with the old paths: no count. Not yet checked in the drill.
- Comma: the owner's comma types in Notepad but GetAsyncKeyState never saw it; it is now also read from WM_KEYDOWN/UP
  and WM_CHAR (10a06ce); posted messages throw the right uppercut.
- Tutorial movies (EA Extras: hay, tcc, cab .nfx, "bypass=1"): they ended 16 ms after starting, the A that chose them
  still down at the movie's first poll (pad trace during a movie: analog A 255). TestPad's MovieHeld leaves out what is
  held as a movie starts until let go: cab.nfx plays (screenshot), A skips it again, B does not (the game's own).
- Next: the owner's check of the haymaker drill and the tutorials; the Quit row is the LAN thread's.

### 2026-12-12 - Number pad, Right Ctrl block, Space haymakers; comma and haymakers still open
- Number pad (NumLock on): 7 9 straights, 4 6 hooks, 1 3 uppercuts; Right Ctrl blocks, aimed with 7 8 9 / 4 5 6 (RT +
  the right stick on CONFIG 1-4, the stick alone on 5/6); Space or left Ctrl the haymaker; Space no longer blocks
  (61dab62, 6b86d5b). Scripted fight: every key and block direction as meant. The owner: number pad and blocks work.
- Comma: in the owner's run (499 key-trace lines, M seen) GetAsyncKeyState never once reported VK_OEM_COMMA, held or
  alone; nothing in the game or SDK hooks keys (no SetWindowsHookEx/RegisterHotKey; raw input is mouse only), layout
  en-US (comma = 0xBC), NVDA has no plain-comma gesture (DragAndDrop add-on: NVDA+comma only). So the key does not
  reach the system's key state on that machine; kbm-test/comma-check.ps1 (outside the repo) reads it the game's way
  outside the game to tell the keyboard from the game. Number pad 3 is the same punch.
- Haymakers: slot trace (FN2_SLOT_TRACE) of 4 against Space+4 and 1 against Space+1: the 0x58-byte input slot differs
  only in the stick path (Space+4 shows ALT:right-hook, the roll under, ALT:left-hook, left-hook), no haymaker flag; the
  game decides later. My Gym's drills count them: lesson object (0x2FC30-0x2FF80) goals at +0x14C + 4*stat, the
  haymaker drill (text 12514/12515, set 3) sets +0x1A0/+0x1A4 = 5, so stats 21/22 are haymaker hooks/uppercuts landed.
  Next: the owner's real haymaker motion on a pad and the My Gym haymaker drill with Space, or a hook on those stats.
- Mac: key reading is GetAsyncKeyState through the SDL shim (number pad, both Ctrls, Space, comma all mapped) and
  input::TakeMouse; typing comes as WM_CHAR, which the SDL host already sends from SDL_EVENT_TEXT_INPUT. Mac laptops
  have no number pad and no right Control, so blocking there needs another key.

### 2026-12-12 - Keyboard and mouse: punch keys by controller config, mouse punching, PC typing works
Branch kbm-input (from lan-netplay facab6a); everything resolves into controller 1's pad in fn2::TestPad before
net::NetPad, so LAN play sees it as a pad.
- Controller configs (FINDINGS.md, Controls): CONFIG 1/2 punch with the right stick (TPC); 3/4 with X Y A B (X+A,
  Y+B uppercuts); 5/6 the same with RT as PUNCH and the right stick blocking. src/game/controls.cpp reads and sets the
  config (0x165C10's rule), hooks 0x11C00 to log the action word (FN2_INPUT_TRACE=1).
- Punch keys U I J K M comma (src/common/punch_input.cpp): left/right straight, left/right hook, left/right uppercut.
  On CONFIG 3-6 they press the face buttons (M = X+A, comma = Y+B, at least 3 input steps and while held); on CONFIG
  1/2, or with Ctrl, they play a stick path (Ctrl: a longer wind-up, meant as haymakers, RT held on CONFIG 5/6). A key
  bound to something else keeps its binding; off while the on-screen keyboard is open.
- Mouse punching (setting mouse_punch): 0 stick speed (default; a stroke of 90 counts or more is a full push, the
  stick holds through a hook's or uppercut's roll and goes back to centre after 45 ms still), 1 stick position (for
  trackpads; the mouse moves the stick, which springs back after 70 ms).
- Evidence: FN2_MOUSE_FILE scripts (rest/move/arc/sweep/key/mode/config/walk/stick/type/char/waitvkb) on Windows, a
  Play Now fight (Skip Training): 3 rounds of U I J K M comma and Ctrl+J K M comma, 30 of 30 the right punch from the
  action word; mouse speed and position modes all six punches; slow hooks at 500-1200 counts/s land; 20-count jitter
  throws nothing. Haymaker recognition not confirmed (no "HAYMAKER!" string seen).
- PC typing on the on-screen keyboard (src/game/typing.cpp, menus.cpp): main's gEH.submitKeyEvent passes no ascii, so
  letters could never reach the keyboard. Now the keyboard fetches keys itself: its localEventHandler starts with
  k = callGF("FN2_VKBKEY").iFlag and realKblocalEventHandler(k, 254, k); the lookup is answered by FE_GetAutoSaveFlag
  whose iFlag (0xDD0E0) is the next typed character, and L3 is clicked while characters wait. Profile Manager's name
  entry: Backspace x3 then "ab1" gives PROFAB1, Enter goes on to "Save this profile now?", also with WM_CHAR posted to
  the window. Letters go in as capitals (a profile name refuses small letters and space). On by default now
  (FN2_PC_TYPING=0 off).
- Next: haymakers (how the game counts one), the owner's play test with a real mouse and a trackpad, mouse hover on
  menus (not looked at).
### 2026-12-12 - Quit Game back on the title menu: the sixth row is LAN PLAY / QUIT

- The sixth title row ("LAN PLAY / QUIT") opens a popup: LAN PLAY (host or join, as before) or QUIT GAME (the quit
  question). B on the title menu still asks to quit. The rules screen opens as "LAN rules" for the reader.
- Tried first: a seventh row (menuarray[6], menuItem6's input over the dead PAL mapping): not drawn, and the cursor
  wraps after the sixth: the title movie has six rows. Game Modes' three rows are fixed in its movie too.
- Checked on the PC: the row, both popup buttons, the quit question (screenshot) and the reader's lines.
- Next: rows added to the movies themselves (the PS2/GC/Xbox menus differ in rows), for LAN PLAY a row of its own.

### 2026-12-12 - LAN play: the host's rules screen, session end on the title menu, quieter reader for the other player
- HOST opens the game's own Settings screen (gSM.changeMainScreen("screensfe/settings") through 0x19EDF0) as the LAN
  rules screen (src/game/lan_rules.cpp). A there keeps the first ten values (difficulty .. fight stoppage) instead of
  saving (FEA_SaveSettings hook in pc_page.cpp; the autosave question answered no), then the host waits with the rules
  on its popup. The host's answer (LanHello.rules) carries them; on the session's first frame each copy reads its own
  settings (FEA_LoadSettings, values seen at 0xC6050 / 0x9E850 / 0xBBB40 for the volumes), applies the rules with
  FEA_SaveSettings (sets only; no disk save) and says them; its own values go back on the title menu. Tested on two
  copies: rules applied and restored "in place" on both (read back after each change).
- Back on the title menu both copies end the session (same frame, 480); the host's controller no longer moves the other.
- The screen reader leaves out the other player's menu moves and changes in a LAN session (boxer and corner select
  still said); a session ends after 10 s of silence (the copy plays on alone).
- Next: a whole LAN fight with cutman and training; boxer transfer.

### 2026-12-12 - LAN play: LAN PLAY on the title menu, host and join
- Title menu: the sixth row is LAN PLAY (popup HOST / JOIN); Quit Game moved to B on the title menu (its own popup).
  goPlayOnline/goOnline/goCareer rewritten so each choice is a callGF name seen at the function table's lookup
  (menus.cpp); popup texts are our buffers (the movie caches string items after the first read).
- Host listens on UDP 41950; joiner broadcasts (and calls 127.0.0.1, FN2_NET_JOIN); on link both close the popup and
  call goPlayNow on the session's first frame. Tested on two copies: host is player 1 (blue), joiner player 2 (red).
- Each menu screen coming up (FeInitScreen) now starts an epoch, a sync point; a held Join press is ignored until let
  go. Fights are flagged by g.fight, not epoch parity. Corner scene: US-style fixed script ([obj+0x24]=1, 0x148F90).
- Checksum covers both boxers (0x138 bytes at +0x130, as US 0x1067E0): 70,600 frames, 10 round breaks in step.
  Commentary picks (0x109FD0) draw from a per-frame shared stream 0 (built, untested).
- Next: drive a whole LAN fight (boxers, venue, cutman, training); host picks the rules; boxer transfer; Mac.

### 2026-12-12 - LAN play: bad networks, adaptive input delay, a resync that is not safe yet
- FN2_NET_LOSS=percent and FN2_NET_LAG=ms make the sender drop and hold packets, to test a bad network on one PC.
  Lockstep never parts over loss (each packet repeats the last 8 frames of input), it waits. 10% loss alone or 40 ms
  lag alone ran at full speed; both together ran at a third of it with 3 frames of input delay.
- The input delay is now picked at each bell by side 0 from the measured round trip (packets carry send and echo
  times; the 90th percentile of the last 200, halved, plus 30 ms, in 20 ms frames, plus one; 2 to 15) and handed to
  side 1 with the random state. FN2_NET_DELAY still fixes it. With 10% loss and 40 ms lag: delay 6, full speed, in step.
- Round 2's start still parted by 2 to 4 frames in 2 runs of about 8 (once with loss and lag, once without). Traced:
  the round start is 0x2EAF0 seeing the between-rounds scene end (0x148CF0 ticks a scripted scene, 0x1483C0 steps it,
  an event 0x145020 calls 0x146560 to end it). In the runs that stayed in step the scene began and ended on the same
  frame on both sides. FN2_NET_TRACE now logs "net: scene" (state, steps) and "net: flow" lines with guest stacks, to
  catch what differs in a failing run.
- Resync after a desync (FN2_NET_RESYNC=1, off): side 0 picks a frame both reach, side 1 sends a 64-bit hash of each
  guest page (user range and the console's 64 MB, not stacks or the kernel's megabyte) over TCP on the same port, side
  0 sends back what differs. FN2_NET_POKE=frame spoils a fight random stream on side 1 to test it. Three tries, all
  crashed the copy on the streaming thread (thread 2C, 0x23AB14) right after, because 135 to 770 pages differ between
  the two copies even when in step (drawing, sound, streaming):
  1. every page apart: 437 pages in 70 ms, then the streaming thread read a torn pointer;
  2. leaving out pages seen apart in a survey while in step: the random streams share a page with stream 0
     (presentation, always apart), so the fight never matched again, and repeated resyncs ended in a crash;
  3. leaving out only the words seen apart in surveys (frames 300 and 3000; 202,000 words): 5,492 words still
     copied, the streaming thread crashed again.
  Per the three-attempt rule this stops here. Ideas for later: pause the other guest threads and leave whole heap
  blocks of the streaming and sound code alone (from their allocation calls), or copy only the fight's objects.
- Next: catch a failing round start with the scene trace, the button-skip test, the menu entry.

### 2026-12-12 - LAN play: a whole fight in step
- The task runner's pass count (0x37FE34, 0x14C920) came out of the load one apart on the two sides (seen at the bell
  with FN2_NET_TRACE: everything else equal). Its parity picks work in 0x126C40, so the sides later parted at the
  round start (0x2EAF0's message flow, now logged as "net: flow" lines). It is now handed over at the bell with the
  random state, and is part of the checksum.
- Result: two copies on one PC, Play Now, Hopkins vs Wright, played through all 5 rounds, the corners, the ring girl
  and the decision (judges 42-48 on both), 57,750 frames in step, no "net: desync". Before: parted 7.5 minutes in.
- Next: a player skipping the corners and replays by button; a heavyweight vs featherweight fight; then the
  main-menu LAN entry, created-boxer transfer and PC to Mac.

### 2026-12-11 - LAN play: lockstep prototype (src/game/netplay.cpp)
- Model: the US release's online fights (read from the US xbe, not needed to build): every frame both sides send
  their controller plus a checksum, a few frames ahead. Here over UDP, set by env vars for now
  (FN2_NET=local_port:peer_ip:peer_port, FN2_NET_SIDE=0|1, FN2_NET_DELAY=frames). Side 0's controller is port 0 and
  side 1's is port 1 on both copies, as one console with two controllers (src/common/test_pad.cpp calls NetPad).
- A frame is the game's pad update 0x935A0 (0x231940 in EA's pad library is hooked too). The random streams are
  seeded at boot from the clock (0x169720, a FILETIME's low word through 0x247A79): one seed in a net game.
- What made two copies part, and the fix for each:
  - Loads: 0xCD910 reads the pads to let START skip, as often as the load lasts. Those reads are not frames now:
    both controllers read empty and the pad table is put back.
  - Menu screens load at different speeds, so frame counts drift by one in the menus. As in the US game the strict
    sync starts at the bell: an epoch starts when game time (0x37DE1C) leaves 0, side 0 sends its random state and
    side 1 takes it.
  - The game's 100 Hz clock thread (0x2346C0, ticks at 0x39D270/0x39D274 that schedule 0x234010's timed calls):
    in a net game it only waits, and each frame adds two ticks.
  - Stream 0 (0x351FB4) is drawn by presentation (commentary picks 0x109FD0, crowd) on audio timing: left out of
    the checksum. Streams 1-3 are the fight's.
- Result, two copies on one PC: in step through the menus and a fight for 3 to 9 minutes (Hard Hits) and up to
  7.5 minutes (Play Now).
- Still parting: the round start (0x2EAF0 waits on 0x163CF0, the match object 0x37FFD0) comes one pad update
  earlier on one side. The task runner 0x14C920 counts a logic pass (0x37FE34) only when no task is waiting, so the
  logic's passes are not locked to the pad updates.
- Tracing aids, all off unless set:
  - FN2_NET_TRACE=1 keeps the last 400 frames of state and of who drew random numbers, and logs them at a desync.
  - FN2_NET_STACK=caller logs the guest stack where a caller draws.
  - FN2_NET_WATCH=guest address puts a hardware write watch on it and names the writer by the code DLL's exports.
- Next: lock the logic passes to the shared frames, or skip the between-round corners, ring girl and knockdown
  replays in net fights (NevEd's suggestion). Then a main-menu LAN entry, created-boxer transfer, PC to Mac.

### 2026-12-09 - Screen reader: career fight prep
- Fight prep (CMFIGHTPREPSINVOICE, src/game/access_menu.cpp PrepText/PrepSay): five rows (trainer, cutman, entrance
  music, entrance effects, entourage), each a choice $7xxx with its price, an account box and the highlighted choice's
  description. Every key redraws the description first ($7101 for $7100's ...; the first $7xxx after the key), the rows
  it touched, then the highlighted row's label $6201..$6205. Before: "CMFIGHTPREPSINVOICE. RONNIE ATLAS. $0. $0 ...",
  moves read the row left or "INVOICE SUMMARY". Now, read once the redraw ends: "Fight prep. Account $18,350, expenses
  $0, balance $18,350. Trainer: BASIC TRAINER, $0. RONNIE ATLAS", up/down "Cutman: BASIC CUTMAN, $0. HERBIE
  BERNSTEIN", left/right "SPEED SPECIALIST, $1,000. MANNY WILLIAMS LOWER POINT REQUIREMENTS ... Balance $17,350".
  Heard on all five rows. Rows by string number: 7100s trainer, 7110s cutman, 7120-7159 music, 7160s and 7300s
  effects, 7200s entourage.
- The descriptions arrived with their first 4 bytes overwritten ("<C4 32 F3 83>Y WILLIAMS" for MANNY WILLIAMS; the
  screen shows it whole): one heap link over a freed buffer, where the known case was 8 bytes. RepairText now handles
  both, finding the whole text again in guest memory by its tail.
- Cutman (src/game/access_sound.cpp): NevEd heard up-left and down-left swapped. 0x36F90 picks the area the left stick
  points at by left or right past a threshold, then up unless the stick is below the middle at all (y < 0), and the
  pick is kept when the stick is let go; on keys, A alone or S let go a moment before A can land on either left area
  (seen: a resting stick at y -2 gives down). The area pointed at (+0x13C) is now read while aiming, before it is
  chosen, and not again when chosen. At NevEd's ask a finished treatment reads only what is left ("Swelling right eye,
  up left" or "No cuts or swelling"); "fine" is said only when aiming at an area.
- Next: Profile manager opens on the loaded profile but says NEW/LOAD.

### 2026-12-09 - Screen reader: cutman damage, the post-fight tables, boxer select
- Cutman (src/game/access_sound.cpp): every area read "fine" because the damage was read through the pad object's
  +0x08, which is a float (1.0), not the boxer. The corner check at 0x38150 runs on the object that owns the pad object
  (its +0x4C) and reads the boxer through that one's +0x08; it is now hooked to remember that object (CornerOwner, with
  pad - 0xD0 as the fallback before it has run). A first logging attempt without pointer checks crashed the game at
  the corner (read at guest 3F800284). Heard in a hard hits fight: "Corner. Swelling right cheek, down left. Swelling
  left cheek, down right ...", "Swelling tool", "right cheek, swelling", "left eye, swelling".
- Post-fight tables (src/game/access_hooks.cpp): cells are kept by widget and read once a burst ends. Fight totals:
  "Fight Totals. Landed of thrown. Total punches: Hopkins 192 of 299, 64%; Wright 97 of 178, 54%. ... Knockdowns:
  Hopkins 6, Wright 1", checked against a screenshot. Judges' scores: "Judge 1: Hopkins 10, Wright 8. Round 1, 10 to 8".
  Hard hits' knockdowns table (ROUND row, no JUDGE label, title KNOCKDOWNS after it) was silent; it is now read as
  "Knockdowns. Hopkins 6, Wright 1. Round 1, 0 to 1 ..." (built, not yet heard) and gives the totals their names.
- Select Controller: no more "Player 2/3/4, not playing" when it opens (changes are read only after the first round
  of texts); heard "Select controller. Player 1, not playing", then "Player 1, red corner, CONFIG: 1".
- Boxer select (src/game/access_menu.cpp): picking the boxer named like the other side's (Ronald Wright against
  Wright) redraws only that name, which was already on screen, so nothing was read. A left/right with a new boxer
  number and nothing new now reads what was redrawn. Heard "RONALD WRIGHT" between Hopkins and Taylor.
- Training options (src/game/access_menu.cpp FinishMove): a move redraws the description, then both rows in screen
  order (so up and down look alike), and the row left was read with the new description ("FOCUS TRAINING, QUICK
  TRAINING WILL ..."). A description that starts with a redrawn row's name now names the row reached and is read
  alone; heard down, down, up, up as QUICK, SKIP, QUICK, FOCUS. The description is drawn twice on some moves, which
  the settings-row rule took for two rows; the new rule runs first.
- Next: hear the knockdowns table and judges' scores in a game.

### 2026-12-09 - Screen reader: the fight store, the pause menu's Select Controller, popup CANCEL
- Fight store item lists (src/game/access_menu.cpp StoreText): each list (and each LT/RT tab) opens with
  FEA_SetStoreType?type=X, then its header, then "FeInitScreen?type=" (a wrong name, the list's own), then every row as
  a name $N and its price or state, then the highlighted row's description $N+1. A move redraws the row left and the row
  reached, then the description, so the description names the row. Before: every text read when a list opened, a move
  said the row left, the description never. Now the list opens with "BASIC TRUNKS. Bank $13,350. HORNET I, EQUIPPED.
  PROFESSIONAL STOCK ..." and each move says the row reached, its price or state and its description. Tried on trunks
  (both tabs), shoes, gear, signature punches, tattoos, scrolling past the seventh row and the purchase popup.
- Select Controller in the pause menu (src/game/access_hooks.cpp): the four "CONFIG: n" texts never change or move;
  the screen object (their parent, at +0x30) keeps player k's text at +0x120+4k and the pad's side at +0xF0+4k
  (-1 not playing, 0 blue, 1 red), found by dumping it between left and right presses. It now says "Player 1, red
  corner, CONFIG: 1", "Player 1, not playing", "Player 1, blue corner, CONFIG: 1".
- From the retired fn2-access add-on (2022f94): a popup's CANCEL ($6) is read as a button, not skipped as a hint
  (Profile manager's popup now says CANCEL).
- Seen once: a description garbled at its start ("?6?ESSIONAL STOCK ...") as the text hook received it, after closing
  the purchase popup; the game's own buffer, not the reader's.
- Next: NevEd tries it (the built-in reader runs only without the add-on's version.dll beside the game).

### 2026-12-08 - Faster saves, the boot freeze gone, a frame stall watchdog
- Saves took about 4 s though the files are written at once. Two Xbox minimums (src/game/save_text.cpp): the storage
  worker (queue object from 0x198B41, thread 0x198698) holds every result for [0x391F38] = 3 s (x1000 at 0x19AEF4),
  now 0; and the popup's default button from the storage manager's vtable+0x0C (0xD4500), -3 for "Saving..." and -1
  for "Save Complete.", which m_stdPopup.showStorageEx turns into setInterval(_resetTimer, -1000 * n), now -1 at most.
  A settings save went from 4.1 s to 1.8 s (FEA_SaveSettings to the next screen); the setting was there after a restart.
- The rare 1.04 s freeze: the storage object's constructor 0x14BFE0 always calls Sleep(1000) (0x234320 from
  0x14C04B), at boot when the save messages load and again wherever one is made. That call is skipped; boot to
  PRESS START went from about 10 s to 5 s, the profile still loads.
- src/game/watchdog.cpp: when no frame has reached the screen for 0.5 s (counted in 0x218960 and 0x219000, the callers
  of D3DDevice_Swap) the game thread's stack is logged, guest functions by FightNight2.dll's exports; not while
  paused unfocused. It found the Sleep(1000) on its first run. Next: the 3.7 s EA Trax freeze if it comes back.
- Once the first start after these hooks hung at "Game code: compiling 0 files"; killed, the next start was fine.

### 2026-12-08 - nevnodev fork: save wording, SDK from the fork, PC typing off for now
- Save and delete messages say "Please don't turn off your device." (src/game/save_text.cpp: the English storage
  locale, locale/ENGLISH.loc, rewritten after 0xD67A0 loads it into [0x3651AC]). Seen in the add-on's speech log.
- The sdk submodule now follows nevnodev/XboxXBERecomp, branch screen-reader (ea22e2d, on f54de77): the settings
  window speaks through the fn2-access screen reader add-on's fn2access_Speak when its version.dll is beside the exe.
- PC keyboard typing on the on-screen keyboard (src/game/typing.cpp): the crash is fixed (the runtime's port poller
  thread ran guest code; characters now wait for the menus' own thread) and each typed character is spoken. But no
  key event has reached the keyboard yet: by name the game's 0x19EDF0 reaches gSM and gEH (gEH.getCurrentLocalEventHandler
  answers "[function]"), yet gEH.submitKeyEvent(code, "254") and _root.gVKB.* calls leave the field, and its sounds,
  unchanged. So it is off unless FN2_PC_TYPING=1. Next: find where the VKB's handler really lives (showVirKB's
  wrapper movie) or route keys through the native APT key path.
### 2026-12-08 - macOS: the game drawn with Vulkan (sdk gpu/vulkan.cpp, KosmicKrisp)
A Vulkan renderer for the SDL host, d3d11.cpp's console path ported function for function with d3d_common shared
unchanged (type-only D3D12/DXGI headers off Windows). Shaders: the generated HLSL through the Vulkan SDK's DXC to
SPIR-V; all 22 shaders a fight uses compile. On the M1 Max with KosmicKrisp (Vulkan 1.4): the EA Sports movie, the
title, Select Venue and a fight at the Staples Center draw correctly at 16:9, 50 frames a second in play
(`FN2_PAD_FILE` fed from scripts/pad/fight.txt shifted 20 s later, `XBE_VK_SNAP` frames). Running it needs the Vulkan
SDK's environment for now (`source ~/VulkanSDK/<version>/setup-env.sh`). Missing: MSAA, SMAA, the settings window,
point draws, visibility counts. Next: an .app bundle carrying the Vulkan loader, KosmicKrisp, MoltenVK and DXC.

### 2026-12-08 - macOS: an SDL window with sound and controllers (sdk runtime/platform/sdl)
The macOS build is now a windowed app (XBE_SDL_HOST, on by default on macOS): an SDL window and event loop, sound
through an SDL audio stream (Core Audio), controllers through core/input.cpp's SDL code, the keyboard by the same
Windows virtual keys as settings.toml has (a small Win32 name layer in platform/sdl, so Windows' files are unchanged).
Release build, the disc image on the command line: boots, the sound on the Mac's output device, the EA Sports logo and
the 36 s intro movie play through. The window is black: the GPU is still the null renderer. Next: the Vulkan backend.

### 2026-12-08 - macOS: a universal CMake build (presets mac-release, mac-debug)
`cmake --preset mac-release && cmake --build --preset mac-release --target FightNight2` on the M1 Max: zydis, toml++,
ImGui and SDL3 fetched, xbe_recomp built, the xbe recompiled (output byte for byte the Windows copy's generated/game),
FightNight2 a universal Mach-O (x86_64 + arm64) in 57 s. For now it is the headless harness host (sdk cmake: off
Windows the harness's stand ins replace window, SDL input, XAudio2 and D3D). Both slices (x86_64 through Rosetta)
play scripts/pad/fight.txt for 150 s: title, Select Venue, the fight from 56 s at 50 frames a second to the end, no
traps. Next: an SDL3 window, audio and input in place of the stand ins.

### 2026-12-08 - macOS: the game runs headless and natively on Apple Silicon (branch mac-port)
Start of the universal Mac build (plan: arm64 + x86_64, Vulkan graphics later). On an M1 Max, macOS 27.2, Apple
clang 21: the generated code (65 files) compiles for arm64 unchanged in 23 s. SDK fork branch mac-port (7564d11, from
f54de77): a macOS memory path (shm_open, the guest space read-write up front because host pages are 16 KB), no x86
intrinsics off x86, ucontext fibers with _XOPEN_SOURCE, the harness build script on macOS (ARCH, spaces in paths, bash
3.2). `GAME=<the iso> scripts/smoke.sh`: SMOKE OK natively on arm64 (menu 67 draws a frame, fight 552, no traps);
the reference renderer's frame 4500 shows the fight at the Staples Center. `ARCH=x86_64` builds too and reaches
the main menu at 60 fps under Rosetta. Next: a CMake path for macOS, then an SDL3 window, audio and input.

### 2026-11-27 - v1.0 tagged again (Harry removed the first v1.0 release)
Harry tested 5e1f0be ("All working") and asked for the release again as v1.0, with new screenshots. README: from the
GPU-VM (1920x800, D3D12, aspect screen) a new hero (the Staples Center, round 1), the main menu with Quit (the top of
fightnight2-menus.webp; Select Boxer kept), fightnight2-pc-in-game.webp (X on Options' Settings screen and the pause
menu's PC SETTINGS panel); text for the in-game PC settings, the widen into a fight, Unlock everything, Quit Game and an
Achievements section (10, 315 points); the tab markers' known issue and the roadmap's achievements gone.
docs/releases/v1.0.md the same. Smoke OK. The old tag v1.0 (d74d861) deleted from GitHub and v1.0 tagged at main; the
workflow makes the draft with the launcher. The package: recomp-vm, a fresh clone at v1.0 (3bce0e4, sdk f54de77), CI=1
build.bat and release-package.bat with LLVM 22.1.3: FightNight2-package.zip 73,526,879 bytes, sha256
6140c5ba5321c35469b86de134bb3edc6ee11e60f40d46d13408d2d5fe0e1628, its .json matching; 28 files, no game code or
assets; in C:\Testing\fightnight2-release-v1.0 (the first package kept in -v1.0-old), the clone deleted. Next: Harry
attaches both to the draft, publishes.

### 2026-11-27 - Ultrawide: no pop at the change of shape (a frame's shape carried by its draws)
Harry: still a pop as the widescreen opens. Cause: the renderers reshaped their targets and cropped the shown frame by
the shape decided *now*, while what they drew and showed was a frame behind (the render thread) or a step behind
(in-between frames, smooth motion on, as Harry plays): around each change a frame or more was cropped or reshaped for
the wrong shape (a 16:9 frame cropped as 2.39:1, zoomed; or the last 16:9 draws stretched into 2.39:1 targets), and
smooth motion blended a 16:9 step into a 2.39:1 one. A shape decided mid-frame also split a frame between the two.
- sdk fn2-frame-shape f54de77 (fast-forwarded into fn2-hold-aspect), only with GameInfo::widen_ms:
  app::LatchFrameAspect takes the shape at the title's present, FrameAspect gives it until the next; every draw
  carries it (gpu::State::frame_aspect); D3D11 and D3D12 reshape their targets at the first draw of a new shape and
  crop the shown frame by the targets' own; in-between frames blend nothing across a change (that step shown as drawn).
- Headless SMOKE OK. GPU-VM (5e1f0be from recomp-vm; D3D11, smooth motion, fps_cap 240, aspect screen, XBE_INTERP_MARK,
  400 grabs at 21 ms into a Play Now fight): the steps at the change shown as drawn (red marks), the scene's scale
  steady frame to frame while the sides open out over about 0.6 s; the fight draws as before. The burst task now runs
  through C:\fn2ctl\burst.vbs (hidden): its console covered most of the screen in grabs.
- Next: Harry's test. Narrowing (a fight back to the menus) is still at once, at a scene change.

### 2026-11-27 - Ultrawide: no snap from the menus' 16:9 into a fight; D3D11 gets the blurred sides

Harry (55cca0c on his 3440x1440, D3D11): "menus 16:9 then I click into a game and it's 21:9"; then: the menu sides
went black, and DX12 should not snap between ultrawide and 16:9. Cause of the black: his settings had renderer
'd3d11' (chosen, not a fallback), which never had bars_backdrop. Seen on GPU-VM at 1920x800 on D3D11 (55cca0c): the
menus pillarboxed black, one snap to 2.4:1 at the fight's first view; pause, PC Settings and back stay 2.4:1.
- SDK fn2-widen 6051f2d (fast-forwarded into fn2-hold-aspect, FN2's own line; no other game uses it):
  GameInfo::widen_ms and app::ShownAspect(): a frame that widens is shown widening over that time (smoothstep),
  its middle at the shown shape and its sides cropped then opening out, never stretched; the bars beside it the
  dimmed copy while it does; narrowing at once (the narrower frame has nothing at its sides). Both renderers'
  BlitFrame. D3D11 gets bars_backdrop as D3D12's (64x36, 8x8 box, x0.45, stretched behind; BlitOptions::mul).
- FN2: widen_ms = 600.
- GPU-VM (a1da040 from recomp-vm, D3D11 then D3D12, 20 ms screen grabs over a Play Now start): the menus and the
  loading screen with the blurred copy at the sides on both; the arena's first frames with the picture's edge moving
  out to the window's sides over about 0.6 s, no snap. VM settings put back. Smoke OK.

### 2026-11-27 - PC Settings in a fight: X on the pause menu opens the pause menu's own Settings panel in a PC mode

Harry: the menu page works (and the B, B crash is fixed); now the same in a fight. The fight's menus are native (no APT
screens loaded), so the pause menu's Settings panel is lent instead (src/game/pc_page.cpp, end):
- The panel: sub_EE1D0 (0x90 bytes), the fight menu manager's state 6 ([[0x365028]+0x30], vtbl+0x98(6), as the pause
  menu's handler 0xECCD0 does for SETTINGS). 7 rows: list rows (0xE0A80, 0xD0: value +0x90, count +0x94, string ids
  from +0x98; vtbl+0x94 sets the value and draws it, +0x6C enables) and 4 volume sliders (0xE0490, 0xA0).
- X on the pause menu (pad hook: the a_fight bind recency) now reaches the game; the next call of the pause menu's
  handler opens the panel in PC mode. While it builds: sliders made list rows (heap 0xA0 -> 0xD0, 0xE0490 ->
  0xE0A80, the same arguments), the row labels' and title's string ids (0x25C 0x277 0x259 0x25A 0x25B 0x264 0x25D,
  SETTINGS 252/17) are ours at the string lookup 0x231D60 (UTF-16 in guest memory); after it, each row gets our
  choices (ids from 0xF000) and value. Kept from the game in PC mode: the live volume preview 0xEE060, the vibration
  buzz 0xEDCE0, the save 0xEDDA0 (A: ours sets the PC settings, app::Save, ApplyDisplay); B's 0xEDD50 puts back the
  volumes it had.
- Rows: Smooth motion, Frame rate cap, Vertical sync, Render scale, MSAA, Edge smoothing, Show frames a second (the
  panel holds seven; the rest stay on the Options page and F1). The fight font has no %: render scale reads 100/150/200.
- Headless: PC SETTINGS drawn in the panel; RIGHT, DOWN, RIGHT, A: "saved: SMOOTH MOTION OFF, FRAME RATE CAP 120, ...",
  back to GAME PAUSED; B: nothing kept (next open shows the old values); the game's own SETTINGS (camera, volume bars)
  as before. Smoke OK.

### 2026-11-26 - PC Settings page: crash after backing out fixed

Harry: PC Settings, B, then B again (on Options): the game crashed. Headless the same: popup YES, B on Options, segfault.
Cause: leaving the page wrote the game's const offsets back into settings.const, but the screen's files are unpacked
afresh each visit and freed when it goes (FN2_APT_LOG: settings.const unpacked just after "PC Settings opened";
Options unpacked again before its FeInitScreen), so the write-back went into freed heap. Now only the copy just
unpacked is edited (PcPageLoaded(file) from the unpack hook) and nothing is written back: the next visit's copy is the
game's own. Headless: NO, then YES, B, B to the main menu, no crash; a second visit shows the PC rows again. Smoke OK.

### 2026-11-26 - PC Settings: a page of the game's own menus (X on Options)

X on Options now opens the game's Settings screen in a PC mode (src/game/pc_page.cpp), in its own style:
- Entry: Options' key handler is now callGF2 (deprecated, never called; 224 bytes): X (INPUTCODE.CIRCLE; FN2 shows
  circle as X, triangle B, square Y) calls callGF("FN2_PCMODE") then goSettings; other keys go to localEventHandler.
- Labels and choices: settings.const keeps file offsets once loaded and is read at each use; in PC mode the rows'
  label and choice items point (offset = target - base, wrapping) at strings of ours in guest memory (mem::AllocSystem),
  shown as written in the row's font; back to the game's offsets when another screen comes up. Each on/off row has its
  own $2/$1 items. Measured: FN2_CONST_TEST pointed $621 at "szSettings=" and the row read so.
- Values: FEA_LoadSettings (0xC60D0) adds each by name: 0xDD0E0 makes an entry {builder, key, -1}, 0xC6050 / 0x9E850
  add a number / bool (thiscall on the entry, a pointer to the value): ours in PC mode for our keys.
- Saving: START calls FEA_SaveSettings (0xC58B0, cdecl), its argument a string by value (length at +0, text at +8):
  22 comma-separated values in the screen's order. In PC mode they set the PC settings (app::Save, ApplyDisplay) and
  the game's save is skipped (ret). B: the game's own "undo all changes?".
- The rows: Display mode, Frame rate cap (30-unlimited), Edge smoothing, Vertical sync, Smooth motion, Aspect ratio,
  Enhanced textures, Sharp text and HUD, Skip intro, Modern buttons, Render scale (100/150/200), the game's volumes
  (theirs), Texture filtering, Unlock everything, Smooth alpha edges, HUD, Show FPS, Pause when not in front, MSAA
  (off/2x/4x): each on a game row of the same shape (Difficulty, Number of rounds, Round length ...).
- Headless: the page drawn with the PC values; Left and START: "PC Settings saved (0,1,0,1,1,0,...)", back to
  Options, the screen the game's again. Smoke OK.
Y on the page is kept from the game (its help is for the rows lent). Not yet: the title still reads SETTINGS (the
header is the shell's, gScreenTitle, the word not in the Settings movie); the pause menu's X still opens the window
(the fight has no APT screens loaded).

### 2026-11-26 - Harry's test of 3064a10; next: a PC Settings page in the game's own menus

Harry on his PC: Unlock everything works; achievements work (the career record read right); smooth motion clean;
Quit Game works; LT/RT markers work. X PC SETUP and X on the pause menu: he wants an in-game settings page (as the
other ports), not the settings window.
Plan: the game's Settings screen (screensfe/settings, rows of option objects, each its own init script: label $id,
choices, focus order) opened in a PC mode: labels and choices through the string lookup ($ids), values substituted
as FEA_LoadSettings (0xC60D0) adds them (0xDD0E0 names a key, 0xC6050 / 0x9E850 add a number / a bool), saving from
FEA_SaveSettings' "name=value&..." string into the PC settings (the game's own left alone), entered by X.

### 2026-11-26 - 3064a10 checked on GPU-VM (Intel Arc, real time)

recomp-vm built 3064a10 clean into C:\Testing\fightnight2-test. On GPU-VM:
- Title menu: QUIT with its strip; A: the game's popup "QUIT / UNSAVED PROGRESS WILL BE LOST. QUIT TO WINDOWS?" with
  NO first; YES quit (Exit 0). B does nothing on it, as on every button popup in FN2 (custmLib m_stdPopup's handler
  takes CANCEL only for its callback popups): left as the game has it.
- Options: "X PC SETUP" in the footer (SELECT's first letter a little faded, the bar's dark left end); X: the settings
  window opened, its pages Display, Graphics, Game, Achievements (new), General, Wheel, Controls, Quit.
- A Play Now fight paused, X: the settings window (the pause menu is not drawn while it is up; the fight is).
- Create Champ's pages: the tab markers LT and RT.
tools/apt/aptdis.py: a function's body disassembled within its size (the old walk was exponential on custmLib).

### 2026-11-26 - HUD at the screen's edges: stopped (a third approach ruled out)

Tried a third way: the fight's HUD as an APT movie (screensbe/hud.apt: each boxer's bars four placed sprites at x 187
and 648.8 of 854) moved out by patching its placements as it loads. Ruled out: no in-fight APT movie is ever loaded in
a fight (FN2_APT_LOG=1, a headless Play Now fight: the front end's and the button icons' files only; no hud, mainBE,
judgescores). The bottom boxes are the game's own 2D models (EAGL's drawer 0x98270 > 0x217F80, the 2D camera
0x362028), squeezed to 16:9 by the renderers (squeeze_screen_programs).
The two earlier tries (2026-11-22): State::hud_layout (skips depth-tested draws, and FN2's HUD is depth tested) and
moving shapes in 0x125280 (the HUD is not drawn there). What would work: an SDK change, HudPiece accepting FN2's
depth-tested pieces and HudMove moving outward in squeezed space ((aspect / layout - 1) x the half width, not inward),
set around the HUD's draw. That is a renderer change for every game (all-games gate). For Harry.
FN2_APT_LOG=1 kept: each APT file as it loads.

### 2026-11-26 - Achievements: Career milestones and three events

Ten achievements (src/common/game_info.cpp, awarded by src/game/achievements.cpp): first pro win, first KO, 10 wins,
10 KOs, 10-0, a title belt, three belts at once (the Career record, read twice a second), a champ created, a fight store
purchase, a career ended (the game functions the menus call by name: menus.cpp's function table lookup).
Found this time from the menus' side: FEA_CareerBoxer_GetSummary (0xAA780) reads the career boxer: profile 0x37FFD0,
career + 0xD68 + slot (short +0xCBC) * 0x38EC, the boxer at the career's +0x38D8; its pro record at boxer + 0x360 +
(byte +0x29 * 0x32 + short +0x46) * 0x2C: wins +5, losses +6, draws +7, KOs +8; belts bytes +0x1A..+0x1F (1 held, 2
once); turned pro byte +5. As 50 Cent's: a count awards only after being seen short of it (a save that has it awards
nothing; another career starts from what it has).
Not yet seen with a real career: headless has none (the log line "career boxer ..." shows the record once one is
loaded; "career record ..." each change). The in-fight result (Play Now wins) still unknown: the fight's screens get
their numbers pushed, not by name. Smoke OK.

### 2026-11-26 - Unlock everything (setting unlock_all, the Game page)

The game asks the profile (0x1659B0) whether an item is unlocked through eleven checkers, thiscall (profile, short id)
returning a bool: the venues 0x162E30 (it also reads the game's venue cheat byte +0xC36, which FEA_VenueCheat sets),
and ten item categories (IsFSItemUnlocked 0xB5720 switches over them: 0x162F10 0x162FB0 0x163050 0x1630F0 0x163190
0x163230 0x163350 0x1633F0 0x163490 0x163530), each a bit of the profile's unlock words. src/game/unlock.cpp: with
unlock_all on, each answers true after the original runs (its log names what was locked); nothing is written, so off
the player's own progress is back. FN2_UNLOCK_ALL=1 for the harness.
Headless, a first boot's profile: venues 0 1 2 5 7 8 10 were locked; Select Venue now steps on past the Staples Center
to Boma Stadium, the Everlast Boxing Center, Training. Smoke OK.

### 2026-11-26 - PC settings from the game's menus: X PC SETUP on Options, X on the pause menu

- Options (screensfe/options.apt): its button footer is set by its sprite's init script (0x21028: m_crossBtn =
  "B,10,$19" ...; FN2 shows the PS2 names circle as X, triangle B, square Y). m_circleBtn was ''; now the constant
  m_rightAnalogBtn rewritten to "B,40,PC SETUP": the footer reads "A SELECT B BACK Y HELP X PC SETUP" in the game's
  own style, today's X disc (buttons.cpp). "PC SETTINGS" pushed SELECT's first two letters into the bar's dark left end.
  A sixth menu row was tried first: shown, but Options' menu (custmLib m_mnMenu) has no sixth row to move to.
- The pause menu is native (sub_F6500 builds it widget by widget; its strings 3612-3616, 6003-6005 in xloc_gm), no row
  added: X while a fight's menu is up (its A disc, a_fight, bound in the last 200 ms; InFight() flips while paused)
  opens the settings window too. No hint on it yet.
- X there: src/game/menus.cpp PcSettingsKey (the pad hook, test_pad.cpp), the press kept from the game.
- Headless: the footer drawn; X (FN2_PAD_FILE) on Options and on the pause menu: "PC SETTINGS (X on ...)". Smoke OK.
Next: Windows check (the settings window from a pad), then unlock all, achievements, HUD at the edges.

### 2026-11-26 - Tab markers drawn as LT and RT

src/common/buttons.cpp: the tab markers' letters (L FD81B39ECEB45181, R 66CCAAF6CAAB897F, 32x32 DXT3, seen bound on
GPU-VM's Create Champ pages with FN2_PICS_LOG=1) are drawn as today's pad has them, "LT" and "RT" in white over the
game's own black badge; while the keyboard plays, the key bound to LT or RT (SHIFT by default for LT). Headless
FN2_BUTTONS_DUMP: both looks drawn. Smoke OK. Not yet seen on screen on Windows.

### 2026-11-25 - Tab markers (LT/RT): where they are, not yet drawn

The old pad's trigger markers are two DXT3 32x32 textures bound together: a grey rounded rectangle (FNV-1a of level 0
CBB599BB6A516449) and a white letter, L FD81B39ECEB45181 (seen bound on the title menu and My Corner, FN2_PICS_LOG=1);
the R 66CCAAF6CAAB897F (GPU-VM, Create Champ's pages, 2026-11-26). Screens with them (L1_button / R1_button in their .const): Create Champ's build, hair, head,
physique, accessories and ratings pages, Career's fight store and fight preps. The disc's bytes do not give the hashes
(not even the A disc's is found in FE\ART, the APT .xsh, PRELOAD: the textures are converted as they load), so the R
needs one bind seen in game. Headless, Create Champ goes through Profile Manager (NEW/LOAD) and the name entry; too
slow to step blind. Next: GPU-VM in real time to a Create Champ page, FN2_PICS_LOG=1; then the two letters drawn as
LT and RT (buttons.cpp, Kind as the face buttons).

### 2026-11-25 - Quit Game on the title menu, in the game's own menu (APT movie edited as it loads)

Harry asked for in-game PC settings, achievements, Quit Game, levelled sound, unlock all, HUD at the edges and the tab
markers. Measured first, sound (WAV of a headless fight, sdk/scripts/wavstats.py): menus -21 dB RMS, fights -18 to -22,
peaks no higher than -4.2 dB, no clipped samples in 129 s: nothing for level_output to do; left off.
The front end is EA's APT (Flash-like) in FEAPT\overlay.viv: BIGF archives, each screen RefPack-packed
(screensfe\NAME.big: NAME.apt, .const, ...). tools/apt/refpack.py unpacks them, tools/apt/aptdis.py disassembles
(AVM1 with EA's opcodes: 0xA2 a pool constant, 0xAE a variable, 0x59/0x5A 0/1, 0xB5 a byte, 0xAF a member, 0xB2 a
method call by name; branch offsets 4-byte aligned, from the instruction's end). Every file comes through the RefPack
decompressor 0x2301D0 (source, destination): src/game/menus.cpp edits the title menu there before it runs.
- The PAL title menu builds five rows; the widget takes six (NTSC: Play Online). Now [4] EA Extras and [5] "$8", the
  string table's QUIT (each language); the GameCube's input mapping (rows 0-5, the sixth goPlayOnline); the sixth
  row's strip (ExtraTapeM, ExtraTape2M at depth 39, placed at y 281) left visible; goPlayOnline's hardware test made to
  pass so its own popup asks, its title and text rewritten in the .const ("QUIT", "UNSAVED PROGRESS WILL BE LOST.
  QUIT TO WINDOWS?", NO first). YES runs goOnline: callGF("FEA_InitEasoApt"), not registered in this release; the
  function table's bsearch (0x260D54 on 0x38F3C8, from callGF's 0xCC650) sees it on MAINMENU and quits.
- Screens: FeInitScreen 0x9A880 names each screen (src/game/screens.cpp, fn2::Screen()).
- Headless: the row with its strip, the popup, YES: "Quit Game (the title menu)", Exit (0). Smoke OK.
Next: the tab markers, unlock all, then the PC settings page and achievements.

### 2026-11-25 - README header titled, as Agent Under Fire's

Harry: the header image in Agent Under Fire's style. docs/img/fightnight2-banner.webp is now 1400x400 (AUF's size): the
walk-out, darkened towards the left, "Fight Night Round 2" in DejaVu Sans Bold 58 and "Native PC port of the Xbox game"
in DejaVu Sans 30, gold #d8c281, at AUF's places (measured from its banner). .local/gpuvm/readme/title.sh makes it.

### 2026-11-25 - v1.0 tagged (a draft release)

Harry tested the packaged launcher (C:\Testing\fn2-launcher-test: the disc, Get the game ready, Play) and asked for the
release. The tag v1.0 (d74d861) pushed: the workflow builds FightNight2Launcher.exe and makes a draft with
docs/releases/v1.0.md as its notes. recomp-vm's clean d74d861 package (fn2-launcher-test2): 73,503,711 bytes, sha256
b32ec36a...2f54ad92bd. The release package (Harry asked for it built for him): recomp-vm, a fresh clone at v1.0 (d74d861, sdk 361b102), CI=1
build.bat and release-package.bat with LLVM 22.1.3: FightNight2-package.zip 73,503,713 bytes, sha256
4bc2ce575143da3222dc5e358b59d68ed31d2bd9426f971042974af579ad1f9d, its .json matching; 28 files, no game code or
assets; in C:\Testing\fightnight2-release-v1.0, the clone deleted. Next: Harry attaches both to the draft, publishes.

### 2026-11-25 - Movies with black sides; the HUD's proportions checked at five shapes

Harry (launcher test, a fresh install with skip_intro off): the EA Sports movie at 21:9 had the menus' blurred copy at
the sides. src/game/movies.cpp marks a movie playing for the length of 0xCD9B0's call (it waits for the movie's end);
FrameHeld (bars_backdrop) is false meanwhile: black sides. Headless log: easports.nfx 1.6-6.7 s, then intro.nfx;
GPU-VM 8e045ea: the logo with plain black at the sides. Smoke OK.
HUD check (Harry asked: 4:3 vs 16:9 vs 21:9), GPU-VM windows 1066x800, 1280x800, 1422x800, 1920x800 (fill and 16:9):
the fight's blue health box 52x39, 62x47, 70x52, 70x52, 70x52 = 0.75, 0.9 and 1 times the frame's height, shape 1.33
to 1.35 (pixel rounding); at 21:9 fill it is at x 274 as at the 16:9 setting (the 2D stays in the 16:9 layout,
squeeze_screen_programs). Main menu, Select Boxer (stats, prompts) and the pause panel, each shape's 16:9 area scaled
to 1422x800: the same layout (only the menu boxers' idle differs). FN2 has no 4:3: a 4:3 window shows the 16:9 frame
with black above and below. README and v1.0 notes corrected: the HUD is not moved to the corners. Tool:
.local/gpuvm/hudcheck/measure.py, seq_hud.txt.
recomp-vm: an incremental build relinked FightNight2.exe and left the older FightNight2.dll, which the game then takes
as stale (game_code.cpp: current when newer than the exe); a folder without compiler\ cannot rebuild it. Open (SDK
cmake): relink the DLL whenever the exe relinks. Releases come from clean builds meanwhile.

### 2026-11-25 - The packaged launcher, as 50 Cent's and Juiced's (CMakeLists.txt, launcher/, prebuilt-test.bat, release-package.bat)

Harry asked for the newer launcher. As 50 Cent's v1.0: XBE_GAME_DLL on Windows (FN2_LINKED_CODE turns it off),
config library FightNight2.dll, game.json package FightNight2-package.zip, prebuilt-test.bat and release-package.bat
(50 Cent's, renamed), tags make a draft release and need docs/releases/<tag>.md, MinGit's busybox edition in
toolchain.json. sdk/launcher and cmake/XbeRecomp.cmake identical to 50 Cent's SDK. docs/releases/v1.0.md written for
the package; README's Getting started too. Linux: recompile and SMOKE OK.
recomp-vm (706c227, out\ deleted first): build.bat FightNight2.exe 6.7 MB, FightNight2.dll 13.0 MB, compiler clang
22.1.3. prebuilt-test.bat: the first start compiled the game's code from the disc in 61 s and waited on "Your game is
built." for Start (closed there it exits 1: not a hang); Enter, and the D3D12 adapter and steady frames. Second start
frames in 12 s. release-package.bat: FightNight2-package.zip 73,503,637 bytes, sha256 f8464758...2c40080b3d, its .json
matching; 28 files, no game code, no assets. launcher.bat: FightNight2Launcher.exe 2.5 MB.
Next: Harry runs the launcher in C:\Testing\fn2-launcher-test (the launcher and the package; recomp-vm cannot see an
ImGui window with his RDP session disconnected); then the tag v1.0 (a draft), the package attached by Harry.

### 2026-11-25 - README in 50 Cent's and Juiced's form, shots from GPU-VM

Harry confirmed the skin flicker fixed on c3c33bb and asked for the README like 50 Cent's and Juiced's.
Fights and walk-ins are not repeatable (the walk-in sequence differs run to run), so the settings shots are one paused
instant replay (pause > Instant Replay, A pauses, BACK hides the panel, Y the shoulder camera) with the settings
switched live between F12 shots: FN2_PAD_FILE's new SET:key=value words (render, msaa, edge, sharpen, aspect, hud;
src/common/test_pad.cpp). 16:9 vs 21:9 are live fight shots 1.4 s apart (the aspect settles in 200 ms). A 4:3 choice
shows 16:9 in FN2 (by design: its 2D is 16:9). The F1 window only shows in desktop captures (F12 saves the game's
frame). docs/img/fightnight2-*.webp: banner (a walk-in), hero, wipe (animated), widescreen, menus, pc-settings
(animated), edges, MSAA, SMAA, sharpening (the Staples Center's corner post, 2x).
Tooling in .local/gpuvm: shot.sh NAME "settings" SEQFILE (a timed pad sequence played on the VM by seq.ps1), route.sh,
readme/make.sh. GPU-VM lent by the Bulletproof session.

### 2026-11-24 - Bodies at step: the shorts tore, pieces with a squashed first bone were missed

GPU-VM on c827bae (bones at step): bodies whole in the lean/punch bursts, but Winky's shorts showed dark slivers in
most in-between frames at one venue (opt2v1 b4); none in step frames or with test B. Cause: a piece whose first bone
is squashed in both steps (cloth) failed the Rigid test, so it was not posed at the step and was blended on its own:
as turning (camera at the step), or from the other boxer's like piece (group 41, 164-167, holds a boxer's own place;
6 draws 50-160 px off). The F11 dump picked draws the same way, so the analyser never saw them.
Fix (sdk): with interp_bones_at_step a draw is skinned also by its program (one that drew a rigid-boned draw this step,
first group affine): it goes through the bone table and the final pass, and into the dump.
Check: headless dumps, tools/interp_dump POSE_AT_STEP=1: before, 905 places off on newly seen draws (to 14 px), then 6
(to 162 px, the other boxer); now 0 of 59.4 million. Programs 4091 and 3C31 now dump 2.5 times the draws. Smoke OK.
tools/interp_dump PGROUPS=1 lists perspective groups per program and their values per step.
GPU-VM on c3c33bb: 8 lean/punch bursts at two venues (480 grabs, in-between frames and steps): bodies and shorts
whole in every grab looked at, the worst in-between spikes (to 17) the camera swinging. In Harry's folder.
Next: Harry tests c3c33bb on his AMD card with smooth motion on.

### 2026-11-24 - Skin flicker: bodies pose at the game's steps, move with the camera (Harry's option 2)

Harry ran the tests: B (bodies not blended) stops the flicker on his card. He chose option 2.
GameInfo::interp_bones_at_step (FN2 on): in an in-between frame, a skinned draw keeps the step's registers, except
perspective groups (last row not 0 0 0 1: the camera transform at c180-183 and the other projections), which are
blended. So the bodies move smoothly with the camera and the ring, and their limbs pose 50 times a second.
The first build (82884bf) held only rigid bones and blended squashed ones. That tore bodies on GPU-VM
(rings/bas2 b1 039, b2 002, b4 054-055); 899b30e holds every non-perspective group.
Check: tools/interp_dump with POSE_AT_STEP=1 on 38 headless dumps: 1 vertex over 2 px off the expected line, against
38952 for a full blend. Smoke OK.
Next: GPU-VM marked lean/punch bursts for torn bodies, then Harry.

### 2026-11-24 - Skin flicker: it is the bodies' blend, on Harry's AMD card only (stopped: write-up)

Harry: the flicker happens with every renderer thread arrangement and with D3D11; testB-bodies-not-blended.bat
(XBE_INTERP_STEP_PROGRAMS with the nine skinned programs) stops it; testA (effects) does not.
His two F11 dumps, through tools/interp_dump: every skinned draw's every output in every replay, run on the CPU
through its own vertex program: 3.45 million positions none over 2 px off the straight line, 96 million other
outputs (colours, texture coordinates, fog) none off it or not finite; no register not finite; no vertex lost (behind
the camera) in a replay that was fine at its step; no pieces drawn as layers by depth (the repeated counts are the two
boxers). GPU-VM (Intel Arc): no flicker, the renderer's state equal to the title's (XBE_CHECK_STATE), the vertex
constant count never stale. So what is computed is right and reaches the renderer; on Harry's RX 7900 XT the bodies
drawn with those blended constants flicker, and with the step's own they do not.
Not known: what his card does differently. Needs his card's output: a GPU capture (RenderDoc or PIX) of a flickering
in-between frame on his PC. Meanwhile choices for him: bodies at the game's steps (testB, a 50 a second judder
against the ring), or bodies with the camera's move only (smooth with the scene, limbs at 50 a second; not built).
Tests kept: XBE_INTERP_STEP_PROGRAMS, XBE_INTERP_NO_TABLE, XBE_INTERP_TABLE_ALL, XBE_INTERP_ROPE_CHECK (textures too),
F11 dumps; tools/interp_dump with COLOURS=1, NONFINITE=1, LAYERS=1, OVERLAY=, SELFTEST=1.

### 2026-11-24 - Harry's F11 dumps: the in-between frames right on his PC too; the renderer's threads next

Harry's two dumps (21:01, flicker seen): tools/interp_dump, 3.45 million vertex places, none over 2 px off the line;
3-4 replays a step (alpha ~0.10, 0.34, 0.57, 0.78). So what smooth motion computes is right on his PC; the flicker is
between it and his screen. Ruled out here since: skinned textures rewritten between steps (0 of ~3,400 a 100 steps,
XBE_INTERP_ROPE_CHECK). Left: the renderer's threads (the prep thread assembles draws later, the record thread),
his GPU or driver (RX 7900 XT; GPU-VM is an Arc A750, clean). Put in his folder: test1-no-prep-thread.bat
(XBE_PRE_ASSEMBLE=0), test2-no-record-thread.bat (XBE_RECORD_THREAD=0), test3-both.bat; and the D3D11 renderer
(settings). Note: an F11 dump stalls the game about 5 s writing 85 MB to the share.

### 2026-11-24 - Skin flicker: F11 dump and analyser; the in-between data proven right here

Harry on 38ed1ed: still flickering (his session: 25 s, counts all 0). Added (SDK 55d6d36, main 96acb57): F11 writes the
last 75 steps of skinned draws (meshes, registers, each replay's registers) beside the exe; tools/interp_dump
(scripts/interp-dump.sh FILE) re-runs each boxer piece's vertex program at the step before (the same mesh's own
draw), its step and every replay, and reports vertices off the straight line (guest pixels). Checked: a planted 5
unit bone shift is found (5,733 draws); 39 dumps covering a headless leaning fight: no vertex over 6 px, the current
table and the old one alike. Also ruled out: body streams not copied (none over 64 KB, the copy area never full); the
renderer's state differing from the title's (XBE_CHECK_STATE on GPU-VM: 2,000,000 draws, 0). So the in-between frames
are computed right here; Harry's flicker is between them and his screen, or in data only his PC produces. His F11
dump will tell which: spikes in it, data; none, the rendering path.

### 2026-11-24 - Retest of the shoulder-spike fix: A/B on one build

Harry asked how sure. XBE_INTERP_TABLE_ALL=1 restores the old table; a check counts table groups whose step-before
value is not the piece's own matched draw's, and the steps with one more than 0.5 off (log each 10 s). Same leaning
headless fight, 2 minutes: old table 23 such steps, up to 3.5 off (an upper-body piece, B0003671 61 indices);
5d71a67 2, up to 2.3 (a majority of pieces outvoting the right value); f7a3be0 (nearest step-before value to now,
not the majority) 2, up to 0.86. GPU-VM 38ed1ed, about 3.5 minutes each at the Staples Center and County Fairgrounds,
leaning and punching: 1 and 2 steps, up to 0.56 and 0.70 off, seams 0. Not shown in pictures: the old-mode headless
moment fell on the arena intro shot, no boxer on screen.

### 2026-11-24 - Shoulder spikes: the bone table took groups from unrelated draws

Harry's recording on f784e33 (05:58): a spike of skin out of the upper shoulder for 1-2 steps while leaning and on a
hit, counts all 0. Probed the table's large turns on a leaning headless fight (.local/lean.txt: LT and the right
stick): register 4 of B00035B1 (an effect's texture transform, (1 0 0 0) one step, (0 0.25 0 0) the next) shared
entries with any bone of equal value, since every matched draw voted (c599660); a boxer's bone equal to it took that
step-before value. SDK fork fn2-hold-aspect 5d71a67: only draws skinned in either step vote, a key includes its
register, and the bone hold measures the table's own turns. Headless: keys with two values ~3000 -> ~250 a 10 s,
seams 0, 431 of 501 blended (bone holds ~14%, matching the turns). GPU-VM 67fa726, Staples and Fairgrounds, lean
then punches, 8 marked bursts: 411-496 of 500 blended, seams 0, shoulders whole in the worst in-between grabs,
a hit included. Also added: steps-held reasons in the log (a bone's turn, nothing moved, a camera cut).

### 2026-11-24 - Skin flicker on f784e33: counts all 0 on Harry's PC, cause not yet seen here

Harry: still flickering on f784e33; smooth motion off stops it. His log (05:48): skinned unmatched 0, outside the
table 0, seams 0, 381 of 463 steps blended. Ruled out since: a tone pop at own <-> in-between switches (marked
bursts: body-area colour change by transition kind, no jump); world_textures (his setting; sharp copies dropped only
at the fight's load, 29 at 51.8 s; tone unchanged with it on, GPU-VM bursts with his settings). The GPU-VM bursts at
1920x800 show the bodies whole. Needed: a recording of the flicker on this build to see what changes.
Note: started a GPU-VM run after lending it to the Bulletproof session; stopped it when told. Ask before using it.

### 2026-11-23 - Skin flicker: every skinned piece matched

Harry: smooth motion off stops the flicker. His fc57a26 log: 308 unmatched skinned pieces and 6,749 groups outside the
table a 10 s. Probed: each had a like in the step before with the same key, rejected as a leap because its first
bone was not a rotation in that step (squashed for a hit). SDK fork fn2-hold-aspect 8cc52e4: skinned in either step
exempts from leap and turning (bones blend linearly); a piece whose like another draw took shares the nearest.
Headless and GPU-VM f784e33 (Staples Center and County Fairgrounds, lean then punches, 8 marked bursts): unmatched 0,
outside the table 0, seams 0 in every 10 s; 430-494 of 500 steps blended; bodies whole in the worst grabs.

### 2026-11-23 - Skin flicker: every matched draw votes in the group table

Harry on 2b5fc6e: still flickering. His log: seams 0, but 26,000-57,000 skinned groups a 10 s outside the table (pieces
whose first bone was not a rotation in both steps were left out, drawn at the step while the body blended). SDK fork
fn2-hold-aspect c599660: every matched draw votes; a tie goes to the step-before value nearest the value now; every
draw takes the table's value for each group it has. Headless: outside 737, seams 0. GPU-VM fc57a26, Staples and
Fairgrounds, lean then punches, 8 marked bursts: outside 216-2,848 a 10 s, seams 0 (2 once), 440-471 of 500 blended,
bodies whole at full size in the worst in-between grabs. Left: ~50-120 unmatched skinned pieces a 10 s at the step.
Asked Harry to toggle smooth motion off if he still sees it, to tell in-between frames from the game's own drawing.

### 2026-11-23 - Skin flicker: one bone table per step, bones blended linearly

Harry: the skin still flickers, no more guesses. Every flicker so far was a body's pieces disagreeing about a shared
bone (one piece blended, another left at its step or matched to the wrong piece). SDK fork fn2-hold-aspect:
- dfafd91: each step, every register group of the matched skinned draws (first group a rotation and scale) is put in
  a table by its value now, its step-before value by majority of the pieces; every skinned draw, matched or not,
  takes each group from it, or its step's own value where none: a shared bone is blended once, the same everywhere.
  A check counts a group blended two ways in one frame, logged each 10 s: headless 10,000-17,000 -> 0; GPU-VM 0.
- 681e0bc: a frame on GPU-VM still showed a chest and an arm parted mid-blend with the check at 0: a piece's bones
  come multiplied by its own bind pose, and a rotation-plus-position blend differs per piece. Groups are blended
  linearly (lerp(A B, C B) = lerp(A, C) B, the same for every piece); interp_bone_hold 30 keeps the shrink of a big
  turn small (2%), about 1 step in 10 held.
GPU-VM 2b5fc6e, Staples Center and County Fairgrounds, LT with the right stick then punches, 8 marked bursts: seams
0, 442-498 of 500 steps blended, bodies whole in every frame in between (spikes checked at full size).

### 2026-11-23 - Smooth motion falling to 50 near the ropes: crossing sections snap alone

Harry on cf86219: the frame rate sat at 50, climbed to 200 and fell back, often. His log: 94-126 of 500 steps
blended in some 10 s; ~800 steps held because a named rope section crossed the near plane (at the Staples Center the
ropes run round the camera, some section behind it most steps). SDK fork fn2-hold-aspect a509786: such a section is
drawn whole at the nearer step (the step before's place, the camera's move undone, up to half way), the rest of the
frame blends; a step is held only for a named draw without the camera's move. Headless 475-487 of 500 blended (was
~160). GPU-VM 286fcca (staging folder; Harry had the test folder open), Staples, LT and the right stick then
punches, 6 marked bursts: 479-498 of 500 blended, almost every grab in between, ropes whole.
recomp-vm now also builds to C:\Testing\fightnight2-stage (exe, pdb, BUILD.txt only) when Harry's folder is busy,
and copies in once it is free.

### 2026-11-23 - Heads and limbs flickering: scaled bones

Harry's recording on 0291715 (Window 23-11-2026 15-07-08.mp4, an amateur gym): heads and shoulders changed every
other frame (pale and red patches). Headless (interp_table): program B0004091 (heads, arms: the boxers' second skin
program) 227 of 1664 unblended and 64 turning, ~5 per piece across 32 replays. Its bones are rigid but scaled 0.98
(row length), so the rigid tests (unit rows within 0.02) failed: no exemption from leap and turning, no quaternion
blend. SDK fork fn2-hold-aspect 2b7d5c3: a uniform scale is allowed (rows of one length, perpendicular), rotation and
scale blended apart. Headless: 94 unblended, 8 turning. GPU-VM cf86219, LT and the right stick then punches, marked
bursts at the County Fairgrounds (6) and My Gym sparring (3, headgear): heads and bodies whole in every in-between
frame, in-between spikes 9 or under in the gym.

### 2026-11-23 - Bodies flickering while leaning (smooth motion): whole bodies dropped from the blend

Harry on 302458d: the bodies still flicker, most while leaning (LT and the right stick). In-between frames at alpha
0.04 showed torn shoulders and arms: some pieces at the step before's pose, others at the new step's. Headless
(interp_table): 96 of 1120 body draws (program B0003671) unblended, always all of one boxer's pieces together while
his head (633 indices) blended. Logged: his first bone (register 0, rigid) moves 4 to 10 units a step, steadily, as
the camera swings or he leans, over kLeap (4): taken for a different draw. SDK fork fn2-hold-aspect 18837ce: a rigid
first matrix is not taken as leapt (nor turning, 310c54e). Headless: 10 of 896 unblended. GPU-VM 0291715, LT held
with the right stick swung (~/scratch/fn2win/lean.sh), 6 marked bursts: the bodies whole in every frame in between.
Seen: while leaning the camera sits by the ropes and many steps hold on the ropes' near plane (130 of 501 blended in
one 10 s): shown at 50 a second there, not torn.

### 2026-11-23 - Bodies torn by landed punches (smooth motion); the knockdown vignette at 16:9

Harry's recording (Window 23-11-2026 11-56-38.mp4) and three screenshots on 2c9ef61, 3440x1440.
- **Bodies:** in-between frames as a punch lands showed the hit boxer's torso crumpled, then in pieces. Bones are
  rigid 4x4 groups from register 0 (rotation, position, 0 0 0 1), c-96 onward. Three causes, SDK fork fn2-hold-aspect:
  blended a number at a time a far-turning bone shrinks (03dc67a: rigid groups blended as quaternions); a piece whose
  first bone turned far was taken as a spinning object, only its place blended, its other bones left at the step
  while the body's other pieces blended (310c54e: not for a rigid first matrix); and skin weighted between bones that
  snap round in one step still tore. A step's largest bone turn is 10-30 degrees, a landed punch sometimes 60-180
  (logged); GameInfo::interp_bone_hold (e0204e5), FN2 45: that step shown as drawn, about 5-10 in 500. GPU-VM 302458d,
  marked bursts while punching: the bodies whole in every frame in between.
- **Knockdown square:** the knockdown's spotlight vignette is top and bottom bands, each in two halves from an edge
  to the middle (-107..320, 320..747 of an 854 wide layout mapped onto the screen). Neither half spans the frame, so
  both were squeezed and the vignette stopped at the 16:9 edges. GameInfo::edge_halves (7634f28), on for FN2: a 2D
  piece from one edge to the middle keeps its edge. GPU-VM 302458d, an idle fight until knocked down: the vignette
  across the frame.
- Ruled out on the way: the round-end fade (one quad 0..640, already full width); the ring's reflection pass.

### 2026-11-23 - Ultrawide after a quit and in the pause menu; smooth motion off in the menus

Harry: quitting a fight at ultrawide, the text flashed for a few seconds before 16:9 came back; then the pause menu
flickered (ffd68d5); then Select Boxer's stats flickered after a quit (debfee0).
- The front end/fight decision (src/game/ultrawide.cpp Decide) waited a second without the fight's 2D (0x125280)
  before going back to 16:9. Measured headless with a pad that pauses and quits (.local/quit.txt, pause.txt): in a
  fight the arena's views never stop for more than 60 ms; paused they stop (on Harry's PC they come back about once a
  second); the pause menu draws its 2D every frame; after a quit both stop at once. Now the fight ends when neither
  has been drawn for 200 ms, and a quit's last view no longer brings the fight's shape back for a frame.
- fn2::InFight (smooth motion's switch) had its own one-second test, true in the menus on Harry's PC (his debfee0 log
  blends 31 frames in its first 10 s, all menus): it is now the same decision. GPU-VM 2c9ef61: no blending in 71 s of
  menus, smooth motion in the fight, none after the quit; Select Boxer's stats steady over 160 grabs from the quit.
- Tried: an arena-views-only rule (ffd68d5: the pause flicker); memory dumps for a pause or fight flag (the fight
  clock 0x37DE1C stops both paused and after a quit; nothing clean found).
- Test folders on recomp-vm tidied (Harry): builds go to C:\Testing\fightnight2-test, captures in fightnight2-captures.

### 2026-11-23 - Ropes: the Staples Center's skinned ropes named; all four rings and the gym validated on GPU-VM

Harry: keep looking. Found by leaving programs out on GPU-VM (XBE_DRAW_SKIP, bisecting): the Staples Center draws its
visible ropes with program AF16804AB89E15AF (131, 463, 529 indices, four of each), skinned: sag bones in the first
registers, the transform at c84 (register 180). Matched by the bone matrices, sections were paired with their
neighbours (the pops at the lens); named but read at register 0 they had no perspective row and were held every step.
- SDK fork fn2-hold-aspect (b485667, 291051a): GameInfo::interp_named_transform (where a named program keeps its
  transform); a step with the camera's move is held only when a named vertex crosses the near plane between the steps
  (behind the camera in both stays behind in between, the blend being linear), and only where the transform is known
  (the 653-index program does more than transform v0: never held by the near plane, as before).
- XBE_INTERP_MARK=1 now works (the console's D3DCLEAR_TARGET is 0xF0): each shown frame marked, the title's own red,
  in between green; ~/scratch/fn2win/spikemarks.py pairs each spike with the marks.
- GPU-VM 4e56296, smooth motion on, 60-grab bursts while punching: Staples Center 6 bursts, Fairgrounds, Viceroy,
  Elevese 3 each, My Gym sparring 1. No rope pops at the lens in any; the highest spikes (at most 21) are camera
  swings, a light flare, or runs of the game's own frames. Held steps are real crossings (the camera against the
  ropes): blended 223-357 of 500 a 10 s at the Fairgrounds, 156-272 the Viceroy, 307-416 the Elevese; those moments
  show at the game's own 50 a second.
- Not done: holding just the crossing sections instead of the whole step (more smoothness against the ropes).

### 2026-11-23 - Rope flicker: one cause fixed, the Staples Center's ropes are another program (stopped)

All four Play Now rings (Staples Center, County Fairgrounds, The Viceroy, The Elevese; the venue list wraps after four)
and My Gym, on GPU-VM with desktop bursts (60 grabs in 1.5 s, FN2Burst; ~/scratch/fn2win/ring.sh, ring2.sh, spike.py
scores each grab against its neighbours).
- **Fixed (SDK df47063):** the game rewrites its 653-index rope sections' vertices in place for its next step; one
  stream in six had changed before the next step's first draw (XBE_INTERP_ROPE_CHECK=1). The render thread, behind by
  the in-between frames, drew torn ropes. Interpolating::Present now waits for the renderer to have read the step's
  own draws. Fairgrounds: spike median 10.6 -> 3.9 (the flicker in Harry's video gone); Viceroy, Elevese, gym clean.
  Game speed unchanged without the grabs (500 steps a 10 s; the grabs themselves slow the VM).
- **Not fixed, Staples Center:** single grabs still show thick ropes and the blue padded rope at the lens with smooth
  motion on, none in 6 bursts with it off. Holding every step with a named draw (XBE_INTERP_NEAR_W=100000) removes
  them; but leaving the 653-index program out altogether (XBE_DRAW_SKIP=B0103131) leaves the ring ropes on screen
  and the pops too: at the Staples Center the visible ropes are drawn by another program, not named, so matched to
  their neighbours like any scenery (the fault fixed for the 653-index ropes two attempts ago). The nearest
  653-index vertex is never under w 100 there (logged); those draws are probably its reflection pass (a 256x256 target).
- Tried and left off by default (SDK 87cc7a4, 62d4608): interp_near_margin (XBE_INTERP_NEAR_W), interp_near_jump
  (XBE_INTERP_NEAR_JUMP 0.3: no change), XBE_INTERP_MARK (draws no mark yet).
- Next: find the Staples ropes' program (XBE_DRAW_SKIP one candidate at a time: B0103671, B0104091, B0103C31,
  B0103171, B01028D1), check whether each venue draws its ropes differently, and name them by code hash in RopeDraw
  (or name rope draws by their texture instead).

### 2026-11-22 - Ropes still flicker with smooth motion (stopped: write-up)

Harry, 9078288 at 3440x1440, fps_cap 240: the ropes flicker on every ring whenever smooth motion is on; his video
(Fairgrounds, 2 s at 240 fps) shows the left and far ropes missing in some frames and drawn at different lengths in
others while the camera barely moves. Reproduced on GPU-VM 9078288 (Fairgrounds, smooth motion on) with 60 desktop
grabs in 1.5 s (a second scheduled task, FN2Burst, C:\fn2ctl\burst.ps1): near rope sections present in some grabs,
gone in the next. The smooth-motion-off comparison was not made: another session started Bulletproof on GPU-VM at 23:15
and its window covered ours (our pad input only reaches Fight Night; our run was stopped by PID).
F3 captures (XBE_CAPTURE_FRAMES) of the same places never show it, in-between frames included (interp_table: 3 replays
a step, every rope section moved by the camera's move). So it shows only at full speed: a race is the lead. Likely:
something a replay reads from the game's memory after the game has gone on to its next step and rebuilt the ropes
(vertices over kCopyBytes 64 KB, or from a base vertex far into a shared buffer, are not kept; an index or constant
read late), which the capture's stalls hide.
Attempts on the ropes so far: interp_pieces off; unblended; named draws by the camera's move only; held at either
camera's near plane; named by program hash (the handle moved between runs). Five; stopped per the rule.
Next: log, for the rope draws, whether KeepVertices kept their stream (bytes, base vertex) at full speed on GPU-VM;
if not kept, keep it (or copy named draws' streams always); then compare against smooth motion off. Until then,
smooth motion off avoids it.

### 2026-11-22 - The ropes shook because they were not recognised: named by program code, not handle

Harry's three shots on 8303063 (3440x1440, Staples Center): rope pieces at different angles. A GPU-VM Play Now at the
Staples Center, three bursts of 30 renderer frames (XBE_CAPTURE_FRAMES): the near red rope jumped from frame to frame.
The capture named the rope program B0103131; RopeDraw asked for B0003131, the handle in the runs it was checked on. A
handle is an address the game allocates, so in these runs the ropes were never named and went back to being matched
section to section, the fault fixed two attempts ago. SDK fork fn2-hold-aspect 2ddd97e: GameInfo::interp_near_hold
gets the program's code hash; RopeDraw names 4D20D4D40AC2A60F with 653 indices and logs any other 653-index program.
Headless: "the ring ropes named" in the fight, steps held as before. SMOKE OK. Main 9078288; Windows build asked.
GPU-VM 9078288, the same Play Now at the Staples Center, three bursts of 30 renderer frames while punching: "the ring
ropes named" in the log; every rope whole and moving smoothly in all 90 frames.
More places, GPU-VM 9078288, smooth motion on, bursts of 30 renderer frames while punching (F3 in the key script):
County Fairgrounds (3 bursts; all 20 ring sections named, 653 indices, every in-between rope section moved by the
camera's move: interp_table 337 of 337 "derived"), The Elevese (3 bursts), My Gym sparring (1 burst in play, 2 on a
trainer tip). Ropes whole and smooth in all of them. One frame at the Fairgrounds (the first of a burst) has a dark
rope-like stick near the camera at the bottom left, gone the next frame; the same kind of piece shows with smooth
motion off, so taken for the game's own near-camera clipping, not proven. The walk-in at the Fairgrounds draws only 2
rope sections.

### 2026-11-22 - Every mode on GPU-VM; the pause menu's untextured pieces kept 16:9

Harry away; tests with no one at the pad (GPU-VM, scripted pad and keys, desktop shots), build 605cf6b then 8303063:
- **Icon:** launcher/icon.ico from Harry's badge (cut from its black, 256 to 16): in the title bar and taskbar.
- **Saves:** a profile made on 2026-11-21 loads after restarts; a new Career (Rebuild Legend: Hopkins) is there after a
  restart; sparring, a fight's result and a created boxer each write profile.sav (19:23, 19:34, 19:38).
- **Career:** Career Central, Trophy Case, Schedule (a fight booked), sparring (jabs, hooks, uppercuts landed from the
  keyboard: IJKL gestures), Training Complete and its unlock, Go Fight: four 2-minute amateur rounds against Romero to
  the judges' scores, corner scenes and round stats, Fight Totals, back to Career Central at 0-1-0, week 5, $300.
- **Create Champ:** all seven tabs (info, physique, build, head shape grid, head features, accessories, ratings), the
  on-screen typewriter, accept and save. **My Gym:** weight lifting, heavy bag (scores), combo dummy (scores).
  **My Corner:** Options, Settings, Controls page list, Profile Manager.
- **Found and fixed:** on a wide frame the pause menu's (and every popup's) orange side strips, selection brackets and
  row bands stood out to the sides of the 16:9 box. They are untextured 2D drawn by program B0101FB1, which computes w
  first, then x, y (beside an rcc), z; gpu::MatrixProgram only knew x, y, z, w in order, so they were never squeezed.
  SDK fork fn2-hold-aspect 899b30e: the four dp4s in any order, each into its own lane of oPos. Seen fixed on 8303063
  (pause, quit training, training tips, the gym's pause). SMOKE OK.
- **Seen, not fixed:** Create Champ's tab markers show the old pad's L and R (modern: LT and RT); the gym drills'
  instruction popups are held at 16:9 with the blurred sides until the drill starts; video memory 584 MB through the
  fights, 951 MB after Create Champ (1,870 textures), 1,073 MB with 519 textures left (kept, not returned; a longer
  soak would tell). Log: no errors but the VM's missing audio device; 1 or 2 frames a 10 s over 30 ms.

### 2026-11-22 - The ropes: matched no more, camera's move only, held at either camera's near plane

Harry's shots of 9750208: the left-hand ropes broken into pieces at different angles (no step held). Two causes:
- The rope sections (49 alike, 25 to 50 in view, plus a pass into a 256x256 target) were paired with the wrong
  sections by the nearest-matrix match and blended toward their neighbours. Named draws (interp_near_hold) are no
  longer matched: each takes the camera's move (was = move * now), so a rope moves as one with the scene. A step with
  no camera move found is held.
- A section beside the camera, in front of it now but behind where it was a step before, was blended through w 0.
  Each named draw's v0 bounds are kept and tested against the derived earlier matrix too.
GPU-VM 84a135a, fps_cap 240, 12 bursts of 30 renderer frames (XBE_CAPTURE_DIR, F3) while moving: the ropes whole and
continuous; the only rope pieces near the camera are the game's own (the same 12 bursts with smooth motion off show
them too, e.g. a black rope across the top when the camera sits behind the ropes). SDK fork fn2-hold-aspect 249a020.

### 2026-11-22 - Smooth motion and the ropes: a near-plane hold instead of special blending

Harry: get the ropes working. The earlier fixes (leave the ropes unblended, or move them with the camera alone) put
parts the game drew from one camera into frames drawn from another. Now the ropes blend like everything else, and a
step whose rope sections reach the near plane (or whose matches in the step before did) is shown as drawn, with no
frames in between: SDK GameInfo::interp_near_hold (fork fn2-hold-aspect dfc2bb1) checks each named draw's vertices
(v0 SHORT3/FLOAT3/FLOAT4 through the program's position matrix c0-c3, gpu::MatrixProgram) as it is recorded.
interp_unblended is gone. The rope program B0003131 reads v0 as SHORT3 (D3DVSDT 0x35), which the check needed.
- Headless CPU-vs-CPU fights: the nearest rope vertex w is 62 (never at the near plane), so no step held.
- GPU-VM 9750208, fps_cap 240, punching: 1,700-1,780 frames per 500 steps. 36 desktop shots and 177 consecutive frames
  from XBE_CAPTURE_DIR/F3 (6 runs of 30): the ropes whole in every one. No step held in that run (the camera did not
  pass through a rope); Harry's recording is what to compare against.

### 2026-11-22 - Smooth motion: the ring ropes, stopped after three attempts

Harry: the ropes are floppy above 60 fps (his 240 fps recording: rope sections near the camera swept across the screen
at wrong angles). The ropes are 49 draws alike (vertex program B0003131, texture 81985300, 653 indices), told apart
only by their matrices; the game rebuilds them each step. GPU-VM (Arc, fps_cap 240) runs a fight at 160 to 180 fps.
1. `interp_pieces` off (SDK GameInfo::interp_pieces): unmatched draws no longer take the camera's move. Headless the
   ropes stayed whole; Harry's recording still showed them flying.
2. The ropes unblended, drawn at the step's place (SDK GameInfo::interp_unblended). GPU-VM: near rope sections floated
   beside the ring, ending in mid-air: the step's camera against the in-between camera the rest is drawn from.
3. The ropes moved by the camera's move alone (interp_unblended draws derive `was` from the most-voted camera move of
   their target). GPU-VM 6e71dab: still floating near sections in front of the boxers.
Ruled out: mismatched sections (in-order and nearest-matrix matching agree on every sample), the "turning" path (0.15%
of rope matches). With smooth motion off the camera also passes close behind the ropes, but the sections are whole.
Thinking: the sections near the camera are clipped by the near plane; an in-between matrix (blended, or the camera's
move applied to the step's) puts their clipped ends somewhere the game never drew them. A fix probably means not
blending a frame whose camera is that close to a rope (hold the step's whole picture), or the camera's real position.
Smooth motion is still on by default; the ropes look right with it off.

### 2026-11-22 - Harry's run of 0c79d15; blurred sides beside the 16:9 menus

Harry: skip intro, modern buttons and mouse clicks in menus work; frame rate stays at 50 with smooth motion; the menus
stay 16:9. His log: a 280 Hz display, fps_cap 60, "frames planned 1.00" (one frame a 20 ms step fits under 60): smooth
motion needs a cap of 100 or more (the setting's help says so now). Menus: the frame is held at 16:9 because their
backgrounds are 16:9 art; Juiced's GameInfo::bars_backdrop (SDK 52e445f, cherry-picked onto fn2-hold-aspect as
65f976b, its local renamed from `small`, a Windows SDK macro, 6876345) shows a dimmed, blurred copy of the frame at
the sides while held (fn2::FrameHeld). GPU-VM e4b208a at 2.4:1: the main menu with blurred sides. SMOKE OK.

### 2026-11-22 - Ultrawide HUD no longer stretched; achievements stopped after five attempts

- **HUD stretched on ultrawide (fixed):** measured on GPU-VM, the fight's HUD box was 69x69 at 16:9 and 69x52 at 2.4:1:
  stretched 1.33 times across. It is an APT overlay movie drawn through EAGL's model drawer (0x98270 > 0x217F80, a 2D
  camera at 0x362028) with flat matrix programs, which the SDK squeezes only with `squeeze_screen_programs`, now on.
  GPU-VM 88f02aa: the box square (50x52), the HUD at its 16:9 place in the middle. A "HUD at the screen's edges" option
  was tried twice (State::hud_layout: skipped, the HUD draws are depth tested; moving shapes in 0x125280: the HUD is not
  drawn there, only the round card and letterbox) and dropped: it would mean moving the APT movie's own objects.
- **Achievements (stopped, 5 attempts):** need a fight's result and the player's boxer.
  1. Int/short/byte counters rising with 20 scripted punches: only sound slots (0x3453F0 table) and input buffers.
  2. The Fight Totals screen's numbers (Hopkins 14/6, Wright 14/10, haymakers 6/2 and 12/9) as a fingerprint in
     virtual and physical memory: no clean block (the totals look computed from a punch log).
  3. A judges' decision (39-37 on three cards, rounds 10,10,10,9 / 9,9,9,10) in either layout: no match but textures.
  4. APT functions FEPM_Result1-4 (0x98FF0 > 0xD3BE0): the memory card dialog's choices, not the fight.
  5. The crowd's fight messages, 0x1732D0 (thiscall: crowd, message; type at +4): 0 fight start, 1 round end, 2
     knockdown, 3-7 the outcome (C_FightDecision), 8 KO moment, 9 before the outcome. They name objects 0x82E85000 and
     0x82E85120 (globals 0x37FC8C, 0x37FC90, 0x37FC7C), but those are allocator blocks, not boxer records, so no winner.
  Useful for a next try: with no corner picked in Select Corner both boxers are the computer's and a fight plays to its
  end headless (four 1-minute rounds with the settings 0x37FFEC bits 18-23 cleared, about 8 minutes); with player 1 in
  a corner, Play Now offers training first (Focus, Quick, Skip). Career boxer records: wins +5, losses +6, draws +7, KOs
  +8 (0xAA300 saves them as nRecW/L/D/KO). Next: a write watch (gdb) on the Fight Totals' source when a punch lands.

### 2026-11-22 - Quality of life: skip intro, hide HUD, sharp 2D, mouse in menus; HUD position and achievements not done

Harry asked for items 1 to 6 of the list of other ports' features. Branch qol.
- **Skip intro movies** (`skip_intro`): hiding the files does not work (the game asks for a missing movie for ever), so
  src/game/movies.cpp returns from the front end movie player 0xCD9B0 (stdcall name, 0, 0; ret 12) for easports and
  intro. GPU-VM (6cd9b45): straight to the title.
- **Hide the HUD** (`hide_hud`, F9): the game's own bHud setting is bit 0 of 0x37FFEF (settings 0x37FFD0 from 0x1659B0,
  +0x1C bit 24; 0xC60D0 saves it as "bHud"; dumps either side of the pause menu's switch read 0x3F, 0x3E). Held clear
  while on. Headless fight: no HUD. (0x39DF36/46 are only the pause menu's item; 0x37E24C a frame parity.)
- **Sharp 2D** (`sharpen_2d`): the SDK's sharp redraw of 2D textures, on (Settings::sharp_2d).
- **Mouse in menus** (src/common/menu_mouse.cpp): left click A, right click B, wheel up and down, out of a fight only (the
  mouse punches and its right button blocks in one). The APT menus have no pointer, so no on-screen cursor.
- **HUD position (not done):** a "HUD at the screen's edges" setting moving the pieces in with State::hud_layout did
  nothing on GPU-VM (the fight's bars are not HudMove's flat matrix pieces); removed. The HUD stays at the edges.
- **Achievements (not done):** found the Career boxer's record (bytes per boxer: wins +5, losses +6, draws +7, KOs +8,
  written as nRecW/L/D/KO by 0xAA300), not yet the pointer to the current boxer nor a fight's result; needs a Career
  boxer to verify on.

### 2026-11-22 - Smooth motion: in-between frames in a fight, the clock unchanged

Harry asked for a higher frame rate with the clock kept right. The game presents every 20 ms in a fight (50 fps at
50 Hz, not 25 as assumed). The SDK's in-between frames (gpu/interp.cpp, GameInfo::step_interpolation) blend each
step's vertex constants with the step before's and draw extra frames up to the frame cap; the game still steps 50
times a second. Setting `smooth_motion` (on), only in a fight (fn2::InFight).
- SDK (fork branch fn2-hold-aspect bf205db): no draw ever matched, because the game rotates three back buffers
  (00A73000, 00BDC000, 0090A000) and the match key held the target's memory; presented surfaces now count as one target
  (other targets keep their address, EoN's environment maps). And they switch on above GameInfo::vblank_hz, not 60.
- GPU-VM (Arc, 1920x800, fps_cap 150, vsync off): 1,245 to 1,279 frames for about 500 steps each 10 s (2.5 to 3 a
  step), 116 to 132 fps shown, the title's step 3 ms, a replay 2 ms; pictures clean in four shots (fight, round start,
  a punch landing). At fps_cap 60 it plans one frame a step: no change from before.
- Needs a cap of 100 or more (2 frames a step) to show: 100, 150, ... with vsync on a high refresh screen.

### 2026-11-21 - Harry's full fight: too fast, ultrawide boxed in; both fixed; on GitHub

Harry created hk21x/fightnight2-recomp and played a whole fight on 163b7f1 at 3440x1440 ("works great"), with two
problems:
- **Too fast:** the 50 Hz finding. SDK `GameInfo::vblank_hz` (fork branch fn2-hold-aspect 8fa489f, default 60): the
  vertical blank thread and the present pacing (app::g_pace_hz) at the title's rate. FN2 sets 50. Headless fight, two
  memory dumps 20 s apart: game time 0x37DE1C advances 0.99 s a real second (1.19 at 60). SMOKE OK at 50.
- **Ultrawide sides:** his screenshot is a knockdown count, letterboxed and held at 16:9, so boxed in on all four
  sides; his log shows every knockdown, replay and round end held the same way. In-fight cutscenes are the arena's 3D
  (widened as play is) with bars past both edges, so they now fill the screen as play does. "Left the fight" needs a
  second of neither the arena's views nor the fight's 2D (a quarter second dropped a walk-in camera cut to 16:9).
- main fast-forwarded to buttons (cf65fc8) and pushed with buttons; the SDK pin is on the fork branch fn2-hold-aspect,
  not fork main yet (gate and Harry's go).

### 2026-11-21 - GPU-VM unattended: keyboard play, a 15-minute fight, pause and quit; two fixes

Harry asked for further steps diagnosed on GPU-VM without him. Driver (`C:\fn2ctl\run.ps1`, copy in .local/): the
game's own scheduled task plays `cmd.txt` (key/down/up/wait); a key reaches the game only when the window is brought
forward with an F24 tap before SetForegroundWindow (an Alt tap opened the window menu and ate keys).
- **Keyboard:** boot to a fight on Enter alone; the prompts show ENTER, BKSP, C, ESC; Select Corner shows a keyboard and
  mouse; W walks in, I/J/K/L throw punches (hits landed), Shift leans, Esc pauses, the arrows move menus.
- **Soak:** 20 chunks of 40 s of random keyboard play (punches, moves, leans, blocks, the right mouse button) in one fight,
  15 minutes: no crash, private memory flat at about 520 to 550 MB, the end-of-round replays letterboxed at 16:9 and the
  corner scenes filling the screen.
- **Fix 1:** the fight's menus (pause, throw in the towel) use their own A, a 32x32 P8 texture (0x0B, FNV
  0249657C4873E4CD, palette applied at bind) the first pass missed; now replaced too. FN2_PICS_LOG applies P8 palettes.
- **Fix 2:** quitting a fight left the frame filled, so Select Boxer stretched. The fight is now the arena's wide
  views or the fight's own 2D (shapes through 0x125280: HUD, pause, towel; the APT front end never uses it): neither
  for a quarter second holds 16:9 again. Seen on GPU-VM (163b7f1): pause full width, Select Boxer at 16:9 after quitting.
- Polish: a prompt's key cap kept within the disc's width (ENTER crowded the menu text).
- Checked: Game Modes > Hard Hits reaches Select Corner. Not reached: Career, Create Champ, My Gym (left for later).
SMOKE OK.

### 2026-11-21 - GPU-VM at 2.4:1: menus and cutscenes at 16:9, the fight filling the screen

99e55f3 (built by recomp-vm) on GPU-VM in a 1920x800 window, aspect auto. The front end is held at 16:9 from the
start: the full-screen 2D backgrounds stretched across the whole width in 6122d15, so now the frame fills the screen
only once wide (over 20 degrees) 16:9 views have been set up for 300 ms, and is held again by a cutscene's bars or a
menu's 8-degree boxer view. The pause menu leaves the camera alone and stays filled. Seen: the main menu pillarboxed with
the modern A and Y prompts; the "Tonight's Fight" cutscene letterboxed and pillarboxed at 16:9; the fight filling
2.4:1 with the arena wider at the sides and the HUD at the screen's edges; Select Boxer's A B Y prompts modern.
Not checkable on GPU-VM: the keyboard pictures (injected keys do not reach the game there; Enter passed the title once,
nothing more); the headless dumps show them.

### 2026-11-21 - Modern button pictures, keyboard and mouse controls, ultrawide

Harry asked for the Xbox buttons mapped and drawn as today's pads, PC controls with their own pictures, and ultrawide
with cutscenes kept at their own shape. Branch `buttons`.
- **Button pictures** (src/common/buttons.cpp, from Juiced's and 50 Cent's): the prompts' A B X Y and START are separate
  32x32 DXT3 textures loaded with the front end; Select Corner's pad is 128x64 (the pad in its upper left), the
  Controls page's 128x128. Found with FN2_PICS_LOG (each bound texture logged with level 0's FNV-1a and dumped). When
  one is bound the renderers get a 4x picture (gpu::SetReplacement): A B X Y as coloured letters on dark discs, START
  as Menu, the pads as today's pad; with the keyboard the bound keys (Enter, Backspace, T, C, Esc) and a keyboard and
  mouse. The Controls page's lines are the game's draws, so each control is drawn where its line ends (measured on
  GPU-VM's 1920x1080 frame); White and Black are shown as LB and RB. Setting `modern_buttons` (on). Headless:
  FN2_KEY_PICTURES=1, FN2_BUTTONS_DUMP=dir.
- **Controls** (My Corner > Options > Controls, needs a profile): configuration 1 (default) has LT lean/body punch, RT
  block, the right stick Total Punch Control, A signature, B illegal blow, X taunt, Y clinch, White signature, Black
  illegal blow, START pause, the left stick and d-pad movement; configuration 4 puts the punches on A B X Y.
- **Keyboard and mouse** (GameInfo::default_keys, mouse_look): WASD moves, the mouse is the right stick (IJKL too),
  Shift leans, Space and the right button block, Enter/Backspace choose and go back in menus and are A/B, F and G
  are A and B in a fight, T taunt, C clinch, E and R White and Black, Esc/P pause, arrows the d-pad.
- **Ultrawide** (src/game/ultrawide.cpp): 0x213400 builds every 3D view's projection and culling planes (camera;
  horizontal fov in degrees, aspect, near, far), about once a frame; in widescreen mode the views ask for 16:9 with the
  fov widened by 4/3 in its tangent (0x133040). A 16:9 view is given the frame's shape and its fov widened the same
  way; `auto_fills_screen`. Headless at FRAME_ASPECT_X100=239: "3D views at 2.390:1 (57.8 degrees across shown at
  73.2)". The 2D is 16:9 and kept in the middle by the renderers.
- **Cutscenes**: the in-engine ones are letterboxed by untextured shapes 854 wide (x -107, 33.5 high) through the 2D
  shape drawer 0x125280 (found with gdb: EndPush from 0x210EB0 from 0x125280 from the frame 0x169200). While one is on
  screen the frame is held at 16:9 (app::HoldAspect): headless, "cutscene begins" at 47.5 s and "ends" at 52.1 s when
  round 1 starts. HoldAspect only worked with aspect_live, so the SDK change is on fork branch `fn2-hold-aspect`
  (08c1db7, over fork main 5af29c1); 50 Cent, the only other caller, is unchanged. It needs the all-games gate and
  Harry's go before fork main.
- SMOKE OK (menu 67, fight 296 draws a frame). Windows build of 6122d15 asked of recomp-vm, for GPU-VM.

### 2026-11-21 - Harry: the Windows build plays into a fight, with sound

Harry ran the Windows build on his PC: "Game launches into a fight, perfect." and "Audio works also". Not yet
reported: whether the game looks 20% fast (the 50 Hz finding below).

### 2026-11-21 - GPU-VM: a fight on the Arc; the game runs 20% fast (50 Hz game on 60 Hz vertical blanks)

58a9ed1 (built by recomp-vm) on GPU-VM (Intel Arc A750, 1920x1080), in `C:\Testing\fightnight2-recomp` with the disc
from `C:\ISOs`, started on the desktop by the scheduled task FN2Run (`C:\fn2ctl\run.ps1`: env.txt, shot.req, stop.req)
and driven through `FN2_PAD_FILE=C:\fn2ctl\pad.txt` (src/common/test_pad.cpp, this commit's parent).
- **Works:** the VP6 movies, title, autosave question, main menu, Play Now, Select Boxer and Select Venue, the "Tonight's
  Fight" intro, two full rounds of Hopkins v Wright with right-stick punches landing, the pause menu, corner scenes
  between rounds. 30 minutes, then a clean exit (code 0). No device loss, no crash, no warnings but one (below).
- **Native widescreen:** the front end and the fight fill 16:9 with round circles and the HUD at the edges.
- Frames: about 600 in 10 s, 1 or 2 over 25 ms; 356 MB of video memory; 29 pipelines. `SHOT` screenshots work.
- **No sound on GPU-VM:** `XAudio2 unavailable` (the VM has no audio device), so sound is for Harry's PC.
- Two small things to look at: a faint box edge left of Hopkins on Select Boxer and pale triangles over the venue
  preview (both in the headless CPU picture too, so probably the game's art), and a pale-blue fragment beside Wright's
  glove in a between-rounds close-up (Windows only so far).
- **Timing bug [console]:** round 2 was on screen (HUD up) for 3:38 to 4:04 real time. In a headless fight, memory dumps
  20.18 s and 18.70 s apart show a game-time float at 0x37DE1C advancing exactly 0.02 a frame (+24.000 over 1,200
  frames, +22.198 over 1,110), so 1.19 s a second, while the millisecond counters 0x39D2C8 and 0x39D778 advance 1,000 a
  second. The game creates a 640x576 device with refresh 0 (the default), which on the Xbox is PAL 50 Hz, and waits on
  the vertical blank (BlockUntilVerticalBlank from 0x169200 and 0xCAC60); the runtime's vertical blank thread
  (sdk runtime/xdk/d3d8.cpp VerticalBlank) always ticks at 60 Hz and presents are paced to 60. So the simulation likely
  runs 20% fast. The game has no 60 Hz option of its own, and PAL 60 on (pal_console) does not change its mode.
  Fix (SDK, all-games gate): vertical blanks and present pacing at 50 Hz for a 576-line (or 50 Hz) mode, ideally with
  the runtime's frame blending for a 60 Hz screen. Harry to confirm the speed by eye on his PC first.

Next: Harry plays the test build for sound and speed; then the 50 Hz vertical blank in the SDK.

### 2026-11-21 - Windows build passes (recomp-vm); widescreen looks native

- recomp-vm built b574ce7 from a git bundle (the GitHub repository does not exist yet): clang 22.1.3, Release, 429
  steps, no errors, "Fight Night Round 2 built." FightNight2.exe 19,705,856 bytes, SHA-256 9886cf1f...c08cac.
  Ready to run, not run: `\\192.168.1.229\Testing\fightnight2-test-b574ce7` (exe, pdb, assets from the ISO, SHA-1s
  checked).
- Widescreen: the xbe has an APT variable `gWidescreenMode` and a `bWidescreen` option in its settings block. Headless
  the default display is 1280x720, so the game has been told "widescreen" all along. A fight frame at OUTPUT=1280x720
  against OUTPUT=1024x768 (vblank 3900; not the same moment) shows narrower boxers and HUD bars at 16:9: anamorphic
  16:9 in the 640x576 buffer, so probably native. Confirm on Windows (circles stay round at 16:9, the HUD in place).

Next: Harry runs the test folder (a fight, the picture at 16:9, the sound, the fight clock against the wall clock for a
50 Hz assumption). Push once hk21x/fightnight2-recomp exists.

### 2026-11-21 - Audio headless: sound from the logo through the fight

`scripts/harness.sh 120 scripts/pad/fight.txt WAV=...`, then `scripts/wavstats.py`: 118 s at 48 kHz stereo, sound from
the EA Sports logo movie (log 2.3 s) on: the intro, the menus' music, the walk-in and the fight, about -20 to -30 dB
RMS, peaks to -5.5 dB, **no clipped samples**. Silent: the first second, and 6 to 7 s, where START cuts the logo and
the intro starts. DSOUND loads its effects image from memory (13 effects). Whether it sounds right is for Windows.

### 2026-11-21 - A PAL console, and the disc's three languages

`src/common/game_info.cpp`: `.pal_console = true` (a PAL-only disc, region 4, like True Crime, NightFire and EoN's PAL
builds: AV region PAL-I with PAL 60 Hz on) and `.languages = {1, 3, 4}` (English, German, French: the disc's
`locale` files and the movies' .nfx/.ger/.fre), so the settings window offers them.
- Log: `kernel: game regions 4: a PAL (60 Hz) console`. The game creates the same 640x576 device either way
  (interval 0 in the menus, 2 in the fight, so 30 fps at 60 Hz). SMOKE OK (menu 67, fight 294 draws a frame).
- Not known yet: whether any game timing assumes 50 Hz. Check the fight clock against the wall clock on Windows.

### 2026-11-21 - Ghidra: no raw NV2A writes outside BeginPush; the SSE2 opcodes are an unreachable path

Ghidra project `~/ghidra-projects/fightnight2` (game.exe from xbe2pe, 20,769 exports, full analysis).
- `scripts/ghidra.sh PushBufferScan`: in the game's .text, the only stores through a pointer register with an NV2A
  method shape are `0x417FC` (SET_BEGIN_END, one dword) in the 9 functions that call BeginPush/EndPush (0x210EB0,
  0x210F30, 0x211140, 0x2111C0, 0x211460, 0x211630, 0x211740, 0x220840, 0x220C00). The 0x284790 and 0x2893xx..0x289Dxx
  stores are code addresses (callback tables), the rest vtables. So everything EAGL writes by hand goes through
  BeginPush/EndPush, which the runtime decodes. **Plan item 2 is answered: no recorded push buffers.**
- The unimplemented SSE2 integer ops (pxor, psraw, psubw, paddw, pmulhuw on xmm) are all in sub_25AFA3, a real
  quantiser loop (abs, add rounding, pmulhuw, sign back). The Xbox's Pentium III has no SSE2, so the console never
  runs it (a CPU-specific path in a shared library); it has no direct callers, and its traps were never hit.

Next: the Windows build through recomp-vm (a bundle, as the GitHub repository does not exist yet), then gpu-vm.

### 2026-11-21 - Repository set up from the SDK template; a fight headless; smoke route

Harry asked to start the Fight Night Round 2 recomp after the research pass (`~/fightnight2-research/RESEARCH.md`).
This commit adds the SDK template, the SDK submodule on fork main (c06f201) and the game's names: target and exe
`FightNight2`, config/fightnight2.toml (hand entries; it includes the scan's config/game.toml), the launcher's release
table (8edb378c... "Europe"), the release workflow, README and CLAUDE.md.

Disc: `C:\ISOs\Fight Night Round 2 (Europe) (En,Fr,De).xiso.iso` on recomp-vm and gpu-vm (SHA-1 6e7e75de..., checked
on both), extracted with extract-xiso into assets/ (666 files, 2.1 GB, one xbe).

Evidence, with no game code or hooks:
- Recompile: 20,769 functions, 448 jump tables, 17 C++ catch blocks (2 continuations), 32 overlapping decodes.
  Unimplemented opcodes: the usual data-as-code set plus single MMX ops (paddw, pmulhuw, psraw, psubw, pxor, 1 to 3
  each); the movies decode, so probably data too (to confirm in Ghidra).
- Headless with START/A presses: no traps, no unimplemented kernel exports. EA Sports and intro movies (VP6) play,
  then title, autosave question, main menu, Play Now (Select Corner, Select Boxer, Select Venue), the walk-in and round
  1 of Hopkins v Wright at the Staples Center, at about 300 draws a frame. Log warnings: `wbinvd` ignored (5 sites)
  and DSOUND export B0057 running its original code.
- B0057 is IDirectSoundBuffer_Pause (the 5849 signature set has no body for it; True Crime names it the same way):
  0x2C4374, 0x1C bytes shaped like Play 0x2C4314 and Stop 0x2C4338. Named by hand; the warning is gone.
- D3D_PresentInterval, the scan's missing data symbol, is render state 127 at 0x2BE72C: the present code compares it
  with 0x80000000 (0x2B23FA, 0x2B25F7), 0x2B5384 stores it. Named by hand.
- Push buffers (plan item 2): RunPushBuffer and CreatePushBuffer are not linked. EAGL calls BeginPush/EndPush at 9
  sites (0x210F20 to 0x22103C); the runtime's EndPush decoder ran them with no stop or dropped primitive logged.
- Smoke route `scripts/pad/fight.txt`: SMOKE OK, menu (Select Venue, vertical blanks 2500 to 2680) 67 draws a frame,
  the fight 274 over the last 300 frames, no traps, 150 s. With `PAD=scripts/pad/boot.txt` it fails: 130 draws a frame
  in that window (the main menu).

Next: Ghidra project `fightnight2` (PushBufferScan for raw NV2A writes outside BeginPush; the MMX opcodes), a Windows
build through recomp-vm, then the picture and audio on gpu-vm.
