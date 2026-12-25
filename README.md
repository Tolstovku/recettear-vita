# Recettear-Vita

**Recettear: An Item Shop's Tale** as a native PlayStation Vita program. It is
a port of [OpenRecet](https://github.com/Francesco149/openrecet), the
open-source C reimplementation of the game's engine. It is not an emulator and
not a video stream: the engine is compiled for the Vita, with a renderer,
sound, controls and loading written for the console.

This project comes **without the game data**. You need your own copy of the
English PC version. You install the ready program on the Vita, and a small tool
makes the data from your copy.

![Recette in her shop](docs/images/shop.png)

*The shop in the full 960x544 picture.*

![A dungeon floor](docs/images/dungeon.png)

*A dungeon floor. More of the room is visible at the sides than in the
original 4:3 picture.*

![A customer orders two weapons](docs/images/order.png)

*A customer places an order. The shop stays wide while you talk and sell.*

![The town map](docs/images/town.png)

*The town map. Screens painted for 4:3 keep their shape.*

<img src="docs/images/bubble.png" alt="The Recettear bubble on the home screen" width="49%"> <img src="docs/images/start.png" alt="The start page on the Vita" width="49%">

*The bubble and the start page on the Vita.*

## What you get

- **The whole game.** The story, the shop, the town and its guilds, the Hall of
  Trials and all five dungeons, all eight adventurers, the ending, New Game+,
  Endless Mode, the Survival modes and Boss Rush.
- **Real widescreen** in the dungeons and in the shop, also while you sell and
  during story scenes in the shop. The picture is not stretched or cut: you see
  more to the left and right.
- **About 60 frames per second** on the Vita at its normal clock speed. See
  [Performance](#performance) for what has been measured.
- **Vita buttons in the game's texts.** Where the PC version says "Button 1",
  this one shows the button you press. If you change the controls, the texts
  change too.
- **Skills on their own buttons.** L, R and the right stick start an
  adventurer's skills directly.
- **Music, sound effects, voices and the opening movie** from your copy.
- **The original save format.** The save file has the same layout as the PC
  version's.
- **No extra plugins** and no overclocking needed.

## Status

All parts of the game are in place, from the title screen to the ending. The
game rules were compared with the original program in detail (see
[How it was checked](#how-it-was-checked)). On the console, single parts were
played and looked at: shop days, sales, guilds, dungeon floors, bosses, all
eight adventurers, saving and loading.

**As it stands now, the game has not been played through from start to finish.
All the verification is based on comparing the code with the original program,
automated runs of separate parts of the game, and short play sessions on a real
Vita. You may find bugs that these checks missed. If you do, please
[open an issue](https://github.com/Tolstovku/recettear-vita/issues) and say where
in the game it happened.**

What you should know before you start:

- **Some screens are 4:3 with black bars**: the title, the town map, the guilds
  and the market, the pause menu, the end of the day, story scenes with a
  painted background, and story scenes in dungeons. Their pictures were drawn
  for 4:3.
- **Finished pictures were compared by eye**, not pixel by pixel. Small
  differences from the PC version are possible.
- **Short pauses** can happen when a new place or a new customer is loaded.

The full list is in [Known issues](docs/dev/KNOWN_ISSUES.md).

## Tested with

Everything in this repository was tested with exactly these versions. Others can
work, but nobody has tried them.

| | Version |
|---|---|
| Game | Recettear: An Item Shop's Tale, English PC version from GOG, installer `setup_recettear_an_item_shops_tale_2.0.0.2.exe` |
| `recettear.exe` | file version 1.0.0.1, 7 October 2010, 5,268,554 bytes |
| Vita system software | 3.65 with HENkaku and taiHEN (its settings can show another number, such as 3.74) |
| VitaShell | 2.02 |
| VitaSDK (only to compile) | 2026.08, build of 25 August 2026, GCC 15.2.0, libraries of 18 November 2026. The setup installs exactly this one |

- **Steam version:** its files are recognised and the parts that are read are the
  same, but nobody has made a complete build from a Steam folder.
- **"Enable unsafe homebrew"** in the HENkaku settings was on. The program is built
  as normal, "safe" homebrew and should not need it, but it was not tried with the
  setting off.

## Quick start

Download two files from the [newest release](https://github.com/Tolstovku/recettear-vita/releases/latest):
`Recettear-Vita.vpk` (the program) and the ZIP (the tool that makes the game data).

**1. Install the program.** Copy `Recettear-Vita.vpk` to the Vita, open it in VitaShell with
Cross and confirm.

**2. Make the game data.** Unpack the ZIP on your computer and give the tool the folder of your
PC game, the one with `recettear.exe`. On Windows, double-click `prepare.bat`: it asks for the
folder. On macOS and Linux, run this in the unpacked folder:

```sh
./prepare.sh "/path/to/Recettear"
```

Your game folder is only read, never changed.

**The opening movie** has to be converted, and that needs FFmpeg. The tool asks before it
installs it. Without it you only miss the movie. To leave the movie out from the start, add
`--no-movie` (Windows: `prepare.bat -NoMovie "C:\path\to\Recettear"`).

**3. Copy the data.** In VitaShell press SELECT. It starts FTP (Wi-Fi) or USB, as set in its
START menu. Copy the whole folder `out/data/VSBT00001` to `ux0:data/VSBT00001`. Then start the
**Recettear** bubble.

The tool can also copy the data over Wi-Fi. With FTP chosen, VitaShell shows the address of
your Vita, for example `ftp://192.168.1.20:1337`:

```sh
./prepare.sh --install 192.168.1.20 "$HOME/Games/Recettear"
```

Windows:

```powershell
.\prepare.bat -Install 192.168.1.20 "C:\GOG Games\Recettear"
```

**You need**

| | |
|---|---|
| A PS Vita | that can run homebrew, with [VitaShell](https://github.com/TheOfficialFloW/VitaShell) and about 850 MB free on `ux0:` |
| The game | your own copy of the English PC version (GOG or Steam), installed or unpacked |
| A computer | Windows 10 or 11, macOS or Linux (Windows: not yet tried on a real PC) |
| Python 3.9 or newer | the tool offers to install it if it is missing |

**Build the program yourself.** `./build.sh "/path/to/Recettear"` (Windows: `build.bat`) makes
the program and the data in one step. It downloads the build tools and needs 3 GB of free space:
[Building](docs/BUILDING.md).

More help: [Installing, updating, backing up saves](docs/INSTALL.md) and
[Questions and problems](docs/FAQ.md).

## Controls

| Button | In menus and scenes | In the shop | In a dungeon |
|---|---|---|---|
| D-pad / left stick | move | walk | walk |
| Cross | confirm, next text | use, talk, go out | attack, pick up, open |
| Circle | back; hold: faster text | | use the chosen skill |
| Square | item details; hold: skip text | look at the shelf item | choose another skill |
| Triangle | | change the camera | |
| L, R, right stick | | | skills 1 to 5 |
| SELECT or START | skip a scene (asks first) | pause | pause |

Every screen is described in [Controls](docs/CONTROLS.md), which also explains
how to change the buttons.

## How it was checked

The original program is the reference. Its own machine code was run side by side
with this port's C code, from the same starting state and with the same button
presses. After every game step the two states were compared: positions, health,
money, prices, stock, random numbers, effects, menus and saves.

| Compared with the original | Amount |
|---|---|
| Story scenes | 215 scripts, 2,840 plays, 2.8 million game steps |
| Shop sales | more than 1.3 million game steps, with and without story events |
| Dungeon floors | 115 floors, 450 game steps each; all 231 normal floors in an earlier round |
| Boss fights | 81 runs, 202,500 game steps |
| Enemies | all 80 types |
| Adventurers | all 8, with their weapon types, skills and charms |
| Map collision | all 91 map files, 70,740 triangles |
| Saving and loading | 3,418 operations |

At the end no difference in the game rules was left, except a few small ones
that are kept on purpose and listed. In these runs 21,150 of the 31,103 code
pieces of the original program were executed. The functions with game rules in
the remaining part were read by hand against the original machine code. What is
left over is mostly drawing, loading, Windows code and unused code.

This does not prove that the port has no bugs. Drawing and sound were checked by
looking and listening. Details:
[Verification](docs/dev/VERIFICATION.md).

## Performance

The game runs its rules at 60 steps per second, as the original does. The
picture is drawn as often as the console can, up to 60 times per second.

<!-- FPS TABLE -->

Measured on a real Vita at its normal clock speed, in the middle of a fight, each
floor for 15 seconds with the display limit and 10 seconds without it. These are
228 floors: all of them, except for the Boss Rush, where 5 of 29 were measured.
"Without limit" shows how much room is left above 60. On three floors the enemies
lost sight of the player before that part, so they have no such value.

| Place | Floors measured | On the display, slowest floor | Without limit, average | Without limit, slowest floor |
|---|---|---|---|---|
| Jade Way | 12 | 59.1 | 113 | 60.5 (13F) |
| Jade Way, bosses | 3 | 59.8 | 102 | 90.8 (5F) |
| Amber Garden | 25 | 59.7 | 98 | 72.3 (28F) |
| Amber Garden, bosses | 5 | 54.9 | 100 | 69.1 (20F) |
| Obsidian Tower | 42 | 59.7 | 123 | 80.0 (43F) |
| Obsidian Tower, bosses | 8 | 59.7 | 118 | 80.3 (10F) |
| Lapis Ruins | 86 | 58.7 | 104 | 59.7 (34F) |
| Lapis Ruins, bosses | 13 | 59.7 | 102 | 72.5 (20F) |
| Crystal Nightmare | 29 | 59.7 | 111 | 75.9 (22F) |
| Boss Rush | 5 | 59.7 | 108 | 74.1 (50F) |

Every floor: [fps.csv](docs/dev/fps.csv).

<!-- /FPS TABLE -->

How the speed
was reached, and what did not help, is written down in
[Performance notes](docs/dev/PERFORMANCE.md).

## Repository layout

```
prepare.sh  makes the game data from your copy (prepare.bat on Windows)
build.sh    builds the program too (build.bat on Windows)
setup.sh    only the part that installs the build tools
src/        the engine in C, from OpenRecet, with fixes
src/vita/   the Vita part: main loop, renderer, sound, controls, CMake build
tests/      unit tests that run on the computer
tools/      scripts that read your game copy
docs/       user guides
docs/dev/   how it works inside
AGENTS.md   short orientation for AI coding agents
```

For developers:
[Architecture](docs/dev/ARCHITECTURE.md),
[Performance notes](docs/dev/PERFORMANCE.md),
[Verification](docs/dev/VERIFICATION.md),
[Changes from upstream](docs/dev/CHANGES_FROM_UPSTREAM.md),
[Known issues](docs/dev/KNOWN_ISSUES.md).

## How this was made

Like the project it is based on, this port is AI-assisted and directed by a
human maintainer. The notes in `docs/dev/` record what was tried, what was
measured, and how a claim was checked, so that others can repeat the work.
Astra 6.3, Claude Opus 5.5 and 5.6, and DeepSeek V4.1 Flash (1214) were
primarily used.

## Credits

- **[OpenRecet](https://github.com/Francesco149/openrecet)** by Francesco149 and
  contributors. The engine in this repository is their work. Without it there
  would be no port. Please support them.
- **EasyGameStation**, who made Recettear, and **Carpe Fulgur**, who brought it
  to English.
- **[Jerma985](https://www.twitch.tv/jerma985)**, for introducing me to the game.
- **[VitaSDK](https://vitasdk.org)** and the Vita homebrew community, and
  **[libvita2d](https://github.com/xerpi/libvita2d)**.
- **[sse2neon](https://github.com/DLTcollab/sse2neon)**, SDL2, FreeType, libpng,
  libjpeg-turbo, zlib, and FFmpeg for converting the movie.

Licenses of the libraries are in [THIRD_PARTY.md](THIRD_PARTY.md).

In loving memory of Andrew Dice / [@SpaceDrakeCF](https://x.com/SpaceDrakeCF)
and Carpe Fulgur.

## Legal

This is an independent, unofficial project. It is not connected with or approved
by EasyGameStation, Carpe Fulgur or Sony. You must own a legal copy of Recettear and
make the data from it yourself. Please do not share the folder `out/`: it contains data
of your game copy.

The bubble icon and the pictures of the start page in the ready VPK, and the screenshots on
this page, show art of the game. It belongs to EasyGameStation and Carpe Fulgur. Apart from
these pictures and short menu texts in the program, the download contains nothing of the game:
no graphics, 3D models, music, sounds, voices, story texts or movie.

The source code is released under the [MIT license](LICENSE). The license gives
no rights to the game itself. All trademarks belong to their owners.
