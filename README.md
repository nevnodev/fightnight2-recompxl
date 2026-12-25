<p align="center">
  <img src="docs/img/fightnight2-banner.webp" alt="Fight Night Round 2, native PC port of the Xbox game: Bernard Hopkins walking out to the ring under the pyrotechnics" width="100%">
</p>

<p align="center">
  <img alt="Platform: Windows and macOS" src="https://img.shields.io/badge/platform-Windows%2010%20%7C%2011%20%C2%B7%20macOS-1f6feb?style=for-the-badge">
  <img alt="Renderer: Direct3D 12, 11 and Vulkan" src="https://img.shields.io/badge/renderer-D3D12%20%C2%B7%20D3D11%20%C2%B7%20Vulkan-b8860b?style=for-the-badge">
  <img alt="Static recompilation of the Xbox game" src="https://img.shields.io/badge/Xbox-static%20recompilation-2ea043?style=for-the-badge">
</p>

<p align="center">
  <a href="#getting-started"><b>Getting started</b></a> &nbsp;·&nbsp;
  <a href="#building"><b>Building</b></a> &nbsp;·&nbsp;
  <a href="https://discord.gg/PQjkKsdtc"><b>Discord</b></a>
</p>

<p align="center">
  <img src="docs/img/fightnight2-hero.webp" alt="Bernard Hopkins and Winky Wright at the Staples Center, at 21:9 with the health and stamina bars in proportion" width="800">
</p>

**The 2005 Xbox boxing game, running natively on PC.** This is not an emulator. The game's own x86 code is statically
recompiled with the [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp) toolkit into a Windows program, with
a new renderer, sound and input underneath: true widescreen up to 21:9 and beyond, smooth motion at high frame rates,
sharper graphics, modern pads, and the PC settings a key away.

This is a fork of [hk21x's port](https://github.com/hk21x/fightnight2-recomp), which made all of that. The fork adds
playing against a friend over a LAN or online, full keyboard and mouse play, a Mac build and a built-in screen
reader; see [What this fork adds](#what-this-fork-adds).

> [!NOTE]
> This project does not include any game assets. You need your own copy of the Xbox game to build and play.

## Table of contents

- [What this fork adds](#what-this-fork-adds)
- [Xbox vs. PC](#xbox-vs-pc)
- [Features](#features)
- [Widescreen and the HUD](#widescreen-and-the-hud)
- [Smooth motion](#smooth-motion)
- [PC Settings](#pc-settings)
- [Custom tracks](#custom-tracks)
- [Achievements](#achievements)
- [Graphics settings](#graphics-settings)
- [Controls](#controls)
- [Playing against a friend: LAN and online](#playing-against-a-friend-lan-and-online)
- [Requirements](#requirements)
- [Getting started](#getting-started)
- [FAQ](#faq)
- [Known issues](#known-issues)
- [Roadmap](#roadmap)
- [Community and support](#community-and-support)
- [Building](#building)
- [Accessibility: the built-in screen reader](#accessibility-the-built-in-screen-reader)
- [Credits and legal](#credits-and-legal)

## What this fork adds
<sup>[(Back to top)](#table-of-contents)</sup>

- **Two players over a network:** LAN PLAY (host or join on the same network, or over Tailscale and similar) and
  ONLINE (through a server, with invite and lobby codes). The two games run the fight in step, as the US release's
  online fights did. See [Playing against a friend](#playing-against-a-friend-lan-and-online).
- **Keyboard and mouse for the whole game:** a key for every punch (they follow your controller configuration),
  haymakers on Space, blocks aimed with the number pad or the arrows, two ways of punching with the mouse (one made
  for trackpads), the mouse pointer in the menus, and typing names straight into the on-screen keyboard. Out of a
  fight only the menus' keys act, so a stray fight key does nothing there. See [Controls](#controls).
- **A Mac build:** `FightNight2.app`, universal (Apple Silicon and Intel), drawn with Vulkan. Like the Windows
  launcher it holds no game code: it builds it from your own disc at the first start.
- **A built-in screen reader** for blind and low-vision players: see
  [Accessibility](#accessibility-the-built-in-screen-reader).
- **Smaller fixes:** saves take well under half the time they did and a one-second freeze at each save is gone; the
  boot is about twice as fast; EA Extras' tutorial movies play instead of closing at once; Quit Game is back on the
  title menu (the sixth row is ONLINE / LAN / QUIT); the save messages say "Please don't turn off your device."

## Xbox vs. PC
<sup>[(Back to top)](#table-of-contents)</sup>

<p align="center">
  <img src="docs/img/fightnight2-settings-wipe.webp" alt="A wipe across a paused instant replay between all settings off and render scale 200%, MSAA 4x and sharpening 50%" width="800">
  <br>
  <i>All extras off vs. render scale 200%, MSAA 4x and sharpening 50%, at 1920x800 (21:9).</i>
</p>

The Xbox drew Fight Night Round 2 at 640x480, at 4:3 or squeezed for a 16:9 TV, with the fights moving 50 times a
second. The port draws it at your screen's resolution and shape, with anti-aliasing and sharpening layered on top of
the game's own picture, and with smooth motion on, the fights at your frame rate.

## Features
<sup>[(Back to top)](#table-of-contents)</sup>

| | |
|---|---|
| **Widescreen** | True proportions on any screen, 21:9 and wider included. The fights fill the screen with the arena's view widened; the menus keep their 16:9 shape in the middle with a dimmed, blurred copy filling the sides, and the sides open out over half a second as a fight starts. |
| **Aspect, changed as you play** | From the screen's shape, 16:9 or fill the screen, applied at once, mid-fight too. |
| **HUD in proportion** | The health and stamina bars, the menus and the button pictures keep their shape and size on any screen: on a wide one they stay where a 16:9 TV shows them, never stretched. **F9** hides the HUD for screenshots. |
| **Smooth motion** | The game moves its fighters 50 times a second; turned on, the fights are drawn with frames in between, up to your frame rate cap: the camera and the ring glide at 144 or 240 frames a second. The game's speed is unchanged. |
| **Sharper graphics** | Render scale up to 200%, MSAA up to 8x, FXAA or SMAA, sharpening, anisotropic filtering, enhanced textures, and sharp text and HUD. |
| **PC Settings** | **F1** opens the settings window anywhere, over the game; the main ones are also in the game's own menus: **X** on Options and **X** on the pause menu. Saved in `settings.toml`. |
| **Arena reverb** | Punches, the crowd and the ring sounds get the arena reverb the console's sound chip put on them, at the levels each venue sets; the **Arena reverb** setting (Game page) turns it off, down or up. **Arena reverb sound** picks whose reverb: the PS2's (the default), the "Studio Large" reverb the PS2 version's sound chip played in every venue, built in; or the Xbox's. |
| **Achievements** | 10, for the Career's wins, knockouts and belts, a created champ, the fight store and a retirement, kept in `achievements.toml` beside the game. |
| **Unlock everything** | One setting (the **Game** page) makes every venue, boxer, and Create Champ and fight store item available; your save keeps its own progress. |
| **Mouse and keyboard** | Total Punch Control on the mouse: flick it for jabs, hooks and uppercuts, as the right stick, or move it as the stick's position (trackpads). Every punch on its own key too, Space for haymakers, Ctrl, right Shift or the right mouse button blocks. WASD moves, left Shift leans. |
| **Mouse in the menus** | A pointer: the row under it is highlighted, click to choose, right click goes back, the wheel moves the selection. |
| **Typing** | Names go straight into the on-screen keyboard from the PC keyboard: Enter is done, Escape cancels. |
| **LAN and online play** | Host or join a fight against a friend from the title menu. |
| **Voice chat** | Talk with the other player during a LAN or online fight: push to talk on the ` key, open mic, or off (Settings > Voice chat). |
| **Save import** | Bring a PS2 or original Xbox profile over: drop a PCSX2 memory card (.ps2), a .psu export, the US PS2 profile file (BASLUS-21161p...) or an Xbox profile.sav on FightNight2.exe, or run `FightNight2.exe --import-save` to pick one. It fills a profile you made in the game (it keeps that profile's name; the old one goes to import_backup). Rankings, boxer records, created boxers and most of the profile's own values come across; a few PS2 flags do not yet. |
| **Controllers** | Xbox, PlayStation and Switch pads with hot plugging and rumble. **Modern button pictures** show today's Xbox pad: LB and RB for White and Black, LT and RT, View and Menu. |
| **Quality of life** | Skip the intro movies, Quit Game on the title menu, hide the HUD (F9), F12 screenshots at full resolution, Alt+Enter for full screen, English, German or French, an optional boot splash (`splash.png` beside the game). |

## Widescreen and the HUD
<sup>[(Back to top)](#table-of-contents)</sup>

<p align="center">
  <img src="docs/img/fightnight2-widescreen.webp" alt="The same punch at 16:9 and at 21:9: the arena widens, the health bars keep their size and place" width="800">
  <br>
  <i>ASPECT RATIO: 16:9 and fill the screen (21:9), in a 1920x800 window, half a second apart.</i>
</p>

In a fight the arena's view is widened to your screen's shape. The HUD, the menus and the button pictures are laid out
for 16:9 and keep that shape and size: on a wider screen they stay where a 16:9 TV shows them, and on a 4:3 or 16:10
screen the whole 16:9 picture fits with black above and below, so nothing is stretched or squeezed. The aspect can be
changed in the settings while you fight, and the view follows at once; a 4:3 choice shows 16:9.

<p align="center">
  <img src="docs/img/fightnight2-menus.webp" alt="The main menu and Select Boxer at 16:9 in the middle of a 21:9 screen, a blurred copy at the sides" width="800">
  <br>
  <i>The menus keep their 16:9 shape on a wide screen, a dimmed, blurred copy at the sides.</i>
</p>

From the menus into a fight, the picture does not jump to the wider shape: the arena's sides open out over about half a
second.

The walk-ins, the replays and the knockdowns fill the screen as the fights do. The movies keep their 4:3 shape, with black at the sides.

## Smooth motion
<sup>[(Back to top)](#table-of-contents)</sup>

The game moves its boxers 50 times a second, as on a PAL Xbox. With **Smooth motion** on (the settings window's
**Game** page) and a frame rate cap above 50, the fights get frames in between the game's own: the camera, the ring
and the crowd move at your frame rate, 144 or 240 frames a second on a fast screen. The boxers move with the camera
and pose at the game's 50 a second, which keeps their skin whole on every graphics card. The menus stay as the game
draws them. A cap of 100 or more shows it best (on a 280 Hz screen, 140 or 280).

## PC Settings
<sup>[(Back to top)](#table-of-contents)</sup>

<p align="center">
  <img src="docs/img/fightnight2-pc-settings.webp" alt="The settings window's Display, Graphics and Game pages" width="720">
  <br>
  <i>The settings window (F1): Display, Graphics and Game.</i>
</p>

**F1** (or Back + Start on a pad) opens the settings window over the game, in the menus or a fight. LB and RB (or
Page Up and Page Down) change its page; changes apply at once unless the page says otherwise.

| Page | Settings |
|---|---|
| **Display** | Monitor, display mode (full screen, borderless, window), resolution, vertical sync, aspect ratio |
| **Graphics** | Render scale, texture filtering, frame rate cap, MSAA, smooth alpha edges, edge smoothing (FXAA, SMAA), scaling filter, enhanced textures, sharpening, CRT look, low latency, frames a second shown, sharp text and HUD, the renderer (Direct3D 12 or 11) |
| **Game** | Language (English, German, French), modern button pictures, skip intro movies, hide the HUD, smooth motion, unlock everything |
| **General**, **Controls** | Pausing when the window is not in front; key and button bindings, the mouse and the sticks |

Everything is saved in `settings.toml` beside the game.

<p align="center">
  <img src="docs/img/fightnight2-pc-in-game.webp" alt="PC settings in the game's own Settings screen from Options, and the PC SETTINGS panel on the pause menu in a fight" width="800">
  <br>
  <i>The PC settings in the game's own menus: X on Options (My Corner), and X on the pause menu in a fight.</i>
</p>

The main PC settings are in the game's own menus too, in its style and with the pad. **X** on Options (My Corner >
Options) opens the Settings screen with the PC settings in place of the game's: display mode, frame rate cap, edge
smoothing, vertical sync, smooth motion, aspect ratio and more; A keeps the changes, B leaves them. **X** on the pause
menu in a fight opens a PC SETTINGS panel with smooth motion, frame rate cap, vertical sync, render scale, MSAA, edge
smoothing and the frames-a-second counter.

## Custom tracks
<sup>[(Back to top)](#table-of-contents)</sup>

Your own songs can play in the game in place of its soundtrack: in the menus and EA Trax, on the loading screens before
a fight, and in the ring entrances. Make a folder named `custom tracks` beside `FightNight2.exe` and put the songs in
it. Each song is a set of files that share one name:

| File | What it is | Needed |
| --- | --- | --- |
| `Name.mp3` | The whole song: the menus and EA Trax play it | Yes |
| `Name.load1.mp3`, `Name.load2.mp3` | Loading screen loops (the game picks one of the two) | No: the loading screen keeps the game's own loop for that place |
| `Name.entrance.mp3` | The ring entrance | No: without one, the game's own entrance music plays |

- `.flac` and `.wav` work as well as `.mp3`, and the files can use any sample rate.
- Name a song `Artist - Title.mp3` and the game's now-playing box shows both. Otherwise it shows the file name as the
  title.
- The game has nine songs, so up to nine of yours are used. Each one takes the place of one of the game's songs. With
  custom tracks on, songs always play in random order.
- **EA TRAX** turns them on: its top row, SONG ROTATION, has a third choice, **RANDOM, CUSTOM TRACKS ON**, next to
  SEQUENTIAL and RANDOM. Pick SEQUENTIAL or RANDOM to turn them off again. EA TRAX itself always lists the game's own
  songs.
- **My Corner > CUSTOM TRACKS** lists your songs, each with an ON/OFF switch. CUSTOM TRACKS at the top turns them all
  off or on, and THE GAME'S OWN SONGS says whether the game's soundtrack still plays alongside them (OFF: only your
  songs play). A keeps the changes, B leaves them. The songs change at once: a song that is playing finishes first.
  The same three choices are the launcher's **Custom tracks** setting (`custom_tracks` in `settings.toml`: 0 the
  game's songs, 1 custom songs only, 2 both); switched-off songs are listed in `custom tracks off.txt`.
- **Loading loops** repeat for as long as the loading screen is up, so make them seamless: cut them on the beat, and
  keep the start and end close to silence or matched to each other, or you'll hear a click where they join. About 5 to 10
  seconds is plenty. MP3s exported by LAME (Audacity, Reaper and most others) loop without a gap.
- On a PC a fight loads in about a second, so turn on **Classic loading screens** in the launcher's settings to keep the loading screen up long enough to hear the loop. An online server's owner can set it for every
  fight on that server.
- **Ring entrances** get an arena reverb, as the game's own entrance music has, so leave an `.entrance` file dry.
- **Loudness:** with **Level custom tracks** on (the default), each song is brought to the loudness of the game's own
  songs (-10.6 LUFS), its loading loops changed by the same amount; a quiet song's few loudest peaks are held just
  under full scale.

The songs are converted each time the game starts (a few seconds for a handful of songs). If a file can't be read, the
log (`logs/fightnight2.log`) says which one and why, and the game's own song stays in its place.

## Achievements
<sup>[(Back to top)](#table-of-contents)</sup>

10 achievements, 315 points, kept in `achievements.toml` beside the game. The settings window's **Achievements** page
lists them with your unlocks.

| Achievement | How | Points |
|---|---|---|
| Turning Pro / Lights Out | Win your first professional fight in Career / win one by knockout | 10 each |
| Contender / Knockout Artist | Win 10 professional fights / score 10 knockouts in one Career | 25 each |
| Perfect Record | Go 10-0 as a professional | 50 |
| Champion / Undisputed | Win a title belt / hold three at once | 50 / 100 |
| Self Made | Create a champ | 10 |
| Dressed to Win | Buy something in the fight store | 10 |
| Hang Them Up | Retire a boxer at the end of a Career | 25 |

## Graphics settings
<sup>[(Back to top)](#table-of-contents)</sup>

Shots of one paused instant replay at the Staples Center at 1920x800, taken one after another on an Intel Arc A750;
the close-ups of the ring's corner post and ropes are enlarged twice.

<p align="center">
  <img src="docs/img/fightnight2-settings-edges.webp" alt="Close-up of the corner post and ropes with all off, MSAA 4x, FXAA and render scale 200%" width="800">
  <br>
  <i>Edges: all off, MSAA 4x, FXAA and render scale 200%.</i>
</p>

- **MSAA** smooths the edges of the 3D scene and keeps textures sharp. The more samples, the slower.

<p align="center">
  <img src="docs/img/fightnight2-settings-msaa.webp" alt="The corner post and ropes with MSAA off, 2x, 4x and 8x" width="800">
  <br>
  <i>MSAA off, 2x, 4x and 8x.</i>
</p>

- **Edge smoothing** works on the finished frame, HUD included: FXAA softens it a little, SMAA keeps it crisper.

<p align="center">
  <img src="docs/img/fightnight2-settings-smaa.webp" alt="The corner post and ropes with edge smoothing off and with SMAA" width="800">
  <br>
  <i>Edge smoothing off vs. SMAA.</i>
</p>

- **Render scale** draws the picture larger than the screen: the smoothest fine detail, and the slowest.
- **Sharpening** makes the picture crisper. Around 50% is a good start.

<p align="center">
  <img src="docs/img/fightnight2-settings-sharpness.webp" alt="The corner post and ropes with sharpening off, 50% and 100%" width="800">
  <br>
  <i>Sharpening off, 50% and 100%.</i>
</p>

- **Smooth alpha edges** soften the crowd's and the ring's cut-out textures, with MSAA on.
- **Texture filtering** keeps the canvas and the crowd sharp at an angle.
- **Scaling filter** chooses how the frame reaches the screen when render scale is not 100%: bilinear, or sharp.
- **Enhanced world textures** double the 3D scene's textures in the background. They use more video memory and can
  cause a brief hitch as new ones appear.

## Controls
<sup>[(Back to top)](#table-of-contents)</sup>

The keyboard and mouse play as controller 1. The punch keys follow the controller configuration chosen in the game
(My Corner > Options > Controls): on configurations 1 and 2 they play the right stick's motions (Total Punch Control),
on 3 to 6 they press the face buttons those configurations punch with. In a fight the mouse is the right stick.

**In a fight**

| Action | Keyboard and mouse | Pad (configuration 1) |
|---|---|---|
| Move | W A S D | left stick |
| Jab, left / right | U / O, or number pad 7 / 9 | right stick |
| Hook, left / right | J / L, or number pad 4 / 6 | right stick |
| Uppercut, left / right | M / period, or number pad 1 / 3 | right stick |
| Haymaker | Space with a punch key | right stick, wound up |
| Punch with the mouse | flick it (Mouse punching: stick speed), or move and pause (stick position, for trackpads) | right stick |
| Lean; with a punch, to the body | left Shift | LT |
| Block | either Ctrl, right Shift, or the right mouse button; held, the guard stays where you aimed it | RT |
| Aim the block | while a block key is held: I / K, number pad 8 / 5 or Up / Down for the head / body; U O J L, number pad 7 9 4 6 or the arrows' diagonals to parry | right stick |
| Signature punch | F, E | A, LB |
| Illegal blow | G, R | B, RB |
| Taunt | T | X |
| Clinch | C | Y |
| Left / right stick click | Z / V | L3 / R3 |
| D-pad | arrows | d-pad |
| Pause | Esc, P | Menu |

The number pad needs NumLock on. A key you bind to something else in the settings window's **Controls** page keeps
that binding instead of its punch; **Punch keys** and **Mouse punching** are on the **Game** page.

**In the menus**

| Action | Keyboard and mouse | Pad |
|---|---|---|
| Move the selection | arrows, mouse pointer, wheel | d-pad, left stick |
| Choose | Enter, left click | A |
| Back | Backspace, right click | B |
| Help | H | Y |
| The screen's X action | T | X |
| Next page / previous page (Create Champ and other screens with pages) | Page Down or Tab / Page Up or Shift+Tab | RT / LT |
| Start button | Esc | Menu |
| Song pages in My Corner > CUSTOM TRACKS (more than eight songs) | the page keys above | RB or RT / LB or LT |
| The on-screen keyboard | type letters and digits, Backspace deletes, Enter is done, Esc cancels | d-pad and A |

Out of a fight the fight's keys (F, G, C, WASD, the punch keys and the rest) do nothing, so a stray key cannot pick
something in a menu.

**Anywhere**

| Action | Key | Pad |
|---|---|---|
| Settings window | F1 | Back + Start |
| Hide the HUD | F9 | |
| Screenshot | F12 | |
| Full screen | Alt+Enter | |

Keys and buttons can be changed in the settings window's **Controls** page.

## Playing against a friend: LAN and online
<sup>[(Back to top)](#table-of-contents)</sup>

Both players need the same version of the game. The two copies play one fight in step, as if two controllers were
plugged into one console: the host is player 1 (blue corner), the other player is player 2 (red).

- **LAN:** title menu, sixth row (**ONLINE / LAN / QUIT**), **LAN PLAY**. The host chooses **HOST** and sets the
  fight's rules on the rules screen; the other player chooses **JOIN**, which finds the host on the same network. For
  a network the search does not reach (Tailscale, ZeroTier, another subnet), put the host's address or name in a file
  `lan-join.txt` beside the game on the joining PC. The game uses UDP port 41950.
- **Online:** **ONLINE** connects through a server someone runs. Add a server by its address (typed on the keyboard,
  or picked letter by letter with the d-pad) and, if it asks for one, the invite code its owner gave you. Then one
  player chooses **HOST**, sets the rules and gets a four-letter code; the other chooses **JOIN** and types that code.
  The games connect directly when they can, and through the server when they cannot. Saved servers are kept in
  `servers.txt` beside the game (address, name and invite code, one a line; delete a line to forget a server).
- The server software and a guide for running one are not public yet. LAN play, and LAN play over Tailscale, need no
  server.

## Requirements
<sup>[(Back to top)](#table-of-contents)</sup>

- **Your own copy of the game:** the European Xbox release (PAL), title id 45410055, `default.xbe` SHA-1
  `8edb378c6f3d9f984751c0a58060485bda189c76`. An `.iso` image of your disc, or a folder with its files.
- **Windows 10 or 11, 64 bit**, and a graphics card with Direct3D 12 (Direct3D 11 also works).
- **Or a Mac:** Apple Silicon, or Intel (built but not yet tested), with Xcode's Command Line Tools installed
  (`xcode-select --install`): the app compiles the game's code from your disc at the first start, in a minute or two
  (about 23 s on an M1 Max).
- **Tested on AMD and Intel Arc graphics:** an AMD Radeon RX 7900 XT and an Intel Arc A750. NVIDIA cards are expected
  to work, as nothing here is specific to a vendor, but have not been tested yet: please report how yours runs.
- **Minimum spec:** any 64 bit processor from the last ten years and a Direct3D 12 graphics card run the game at its
  own pace; smooth motion at 144 frames a second and more wants a recent graphics card.

## Getting started
<sup>[(Back to top)](#table-of-contents)</sup>

`FightNight2Launcher.exe` does everything for you: no Visual Studio, no Git, no command line, nothing installed in
Windows and no admin rights needed. It and a build from source both make the game's code on your own PC from your own
disc: it is never downloaded, only the program around it.

1. Download `FightNight2Launcher.exe` from the [latest release](https://github.com/nevnodev/fightnight2-recompxl/releases/latest).
2. Put it in a folder of its own with a short path (for example `C:\Games\FightNight2`) and run it. Everything it makes
   goes in a `FightNight2` folder beside it. Windows may warn about an unrecognised app: choose **More info**, then
   **Run anyway**.
3. **Your game:** choose your disc image (`.iso`) or the folder with the disc's files. The launcher checks that it is
   the supported release (Europe).
4. **Get the game ready:** the launcher downloads the game's package (the program and a compiler, no game code), then
   your PC builds the game's code from your disc, in about a minute. You can stop at any time; it carries on where it
   left off.
5. **Play.** In the game, **F1** opens the PC settings.

When a new release is out, the launcher offers it at the top of its window: **Update the launcher**, then **Update**.
The game is built again with the new version, keeping your saves and settings.

Files, all under the `FightNight2` folder beside the launcher:
- `play\`: `FightNight2.exe`, `FightNight2.dll` (the game's code, built on your PC), `settings.toml`, `hdd\` (your
  saves and records), `logs\`, `screenshots\`, `compiler\`
- `launcher.log`, the launcher's log (send it with any problem)

To remove everything, delete the launcher and its `FightNight2` folder (keep `play\hdd` if you want your saves).

**On a Mac:** download the `FightNight2.app` zip from the release and unzip it. Beside the app, make a folder named
`assets` and put your disc's `.iso` (or the disc's files) in it; the game looks for `assets` in the folder holding
the app and up to five folders above. The app is not notarized, so open it the first time with right click (or
Control-click) > **Open**, then **Open** again. The first start checks the disc and builds the game's code from it, in
a minute or two; it needs Apple's Command Line Tools, which macOS offers to install if they are missing. Later starts
go straight to the game. The app holds the runtime only, never the game's code.

## FAQ
<sup>[(Back to top)](#table-of-contents)</sup>

<details>
<summary><b>Is this an emulator?</b></summary>
<br>
No. The game's x86 code is translated ahead of time into C++ and built as a Windows program. The Xbox's graphics,
sound and input are rebuilt for the PC underneath it. That is what makes true widescreen with the HUD in proportion,
smooth motion at high frame rates and Total Punch Control on the mouse possible.
</details>

<details>
<summary><b>Why do I need my own copy of the game?</b></summary>
<br>
The game belongs to its rights holders. This project shares only its own work: the game's code and assets are made
from your disc when you build.
</details>

<details>
<summary><b>Smooth motion is on, but the fights look no smoother.</b></summary>
<br>
Smooth motion draws frames in between up to the frame rate cap: set the cap (F1, <b>Graphics</b>) to 100 or more,
with vertical sync off or a fast screen. With a cap of 60 there is little room for frames in between.
</details>

<details>
<summary><b>Something is wrong. What should I send?</b></summary>
<br>
The first lines of the log in <code>logs\</code> beside the game list your settings and GPU. Please include that file
when you report a problem on the <a href="https://discord.gg/PQjkKsdtc">Discord server</a>.
</details>

## Known issues
<sup>[(Back to top)](#table-of-contents)</sup>

- **Smooth motion:** the boxers' limbs move at the game's 50 a second while the camera and the ring are smooth.
- **My Gym:** the drills' instruction pop-ups stay at 16:9 in the middle of a wide screen.
- **Not yet covered by testing:** NVIDIA graphics cards.
- **LAN and online play** are new: a fight over a slow or lossy network runs with more input delay, and the fights
  have not yet been tested between many different networks. Report what you see.
- **The Mac build** is newer and less tested than the Windows one.

## Roadmap
<sup>[(Back to top)](#table-of-contents)</sup>

- **The boxers' limbs smooth too** with smooth motion, on every graphics card.
- **Online play:** the server software and a guide to running one.
- **The Mac build** packaged as an app.

## Community and support
<sup>[(Back to top)](#table-of-contents)</sup>

Join the [Discord server](https://discord.gg/PQjkKsdtc) for help getting the game running, to report problems, and
to talk about the port with other players.

## Building
<sup>[(Back to top)](#table-of-contents)</sup>

For developers.

1. Clone with submodules: `git clone --recurse-submodules https://github.com/nevnodev/fightnight2-recompxl`.
2. Put your disc in `assets`: an `.iso`, or `default.xbe` with the game's folders beside it.
3. Install Visual Studio 2022 with **Desktop development with C++**, **C++ Clang tools for Windows** and **C++ CMake
   tools for Windows** (`build.bat` offers to add the last two), and run `build.bat`. The first build recompiles the
   game and takes a while. `FightNight2.exe` is in `out\build\release`.

On a Mac (Xcode's command line tools, CMake and the Vulkan SDK): `cmake --preset mac-release`, then
`cmake --build --preset mac-release --target FightNight2` (a universal build).

## Accessibility: the built-in screen reader
<sup>[(Back to top)](#table-of-contents)</sup>

The game can read its menus aloud for blind and low-vision players. Most players never notice it: it only turns on
when a screen reader is running.

- **Windows:** it speaks through [NVDA](https://www.nvaccess.org/), with NVDA's controller client
  (`nvdaControllerClient64.dll`) beside the game; the release package includes it.
- **Mac:** it speaks through VoiceOver.
- **The setting:** **Screen reader** on the settings window's **General** page (`screen_reader` in `settings.toml`):
  Automatic (on while NVDA or VoiceOver runs; the default), On or Off. It applies at the next start.

What it reads:
- Each menu screen's name, the highlighted item, and the item you reach each time you move (with the mouse too).
- Settings as "label, value", and the new value when you change one; popups and questions with their buttons.
- Corner, boxer and venue select, Create Champ's rows and ratings, Career's screens and schedule, the fight store,
  profiles by name in Load Profile and Profile Manager, EA Trax, help screens, and the judges' scores after a fight.
- The on-screen keyboard: the key you move to, each letter typed or deleted, and a refused name's message.
- My Gym's heavy bag and combo dummy with tones (high for the head, low for the body), and the cutman between rounds.
- LAN and online popups, and the PC settings window (F1).

**Keys:** Ctrl+Shift+R says the last announcement again. Ctrl+Shift+M writes a numbered marker in
`logs\fn2-access.log`, which helps when reporting something that was not read right.

NVDA's controller client is NV Access's, under the GNU LGPL 2.1.

## Credits and legal
<sup>[(Back to top)](#table-of-contents)</sup>

- [hk21x (Harry)](https://github.com/hk21x/fightnight2-recomp), who made the port this fork builds on: the
  widescreen, smooth motion, graphics, PC settings, achievements and launcher are his work.
- [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp), the recompiler and runtime this is built on.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) for the overridable function layout and instruction hooks.
- [Zydis](https://github.com/zyantific/zydis) for decoding x86 instructions, [toml++](https://github.com/marzer/tomlplusplus)
  for the configs, [Dear ImGui](https://github.com/ocornut/imgui) for the settings overlay and
  [SDL](https://github.com/libsdl-org/SDL) for the window, input and controllers.

*Fight Night Round 2* © its respective rights holders. Developed by EA Chicago and published by Electronic Arts. This
is an unofficial fan project, not affiliated with or endorsed by them or by the boxers. No game code or assets are
distributed: they are made from your own copy of the game.
