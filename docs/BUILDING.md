# Building (for developers)

**You do not need this page to play.** Install the finished VPK and run `prepare`:
[Installing](INSTALL.md). This page is only for people who want to change the program and
build it from the source code. Get the source code with Git or with "Code", "Download ZIP" on
GitHub. The ZIP of a release only has `prepare` in it.

## Quick start

In the folder of this repository, with the folder of your own PC game:

```sh
./build.sh "/path/to/Recettear"
```

On Windows, double-click `build.bat`, or run `.\build.bat "C:\path\to\Recettear"`.

This one command:

1. checks your game folder,
2. shows which build tools are missing, asks, and installs them,
3. builds the program and prepares the game data.

The result is in the folder `out/`. Go on with [copying it to the Vita](INSTALL.md#3-copy-both-to-the-vita).

**If something goes wrong,** read on. The rest of this page explains every step, how to do
it by hand, and [what the messages mean](#if-the-build-fails).

## 1. What you need

**The game.** Your own copy of the **English PC version** of Recettear. The
build reads the folder that contains `recettear.exe`. It does not change
anything there.

- GOG version, installer 2.0.0.2: tested.
- The GOG version is a Windows installer. On Windows, just install the game. On
  macOS or Linux, first unpack it, for example with `innoextract`, or copy the
  installed folder from a Windows computer.
- Steam version (App ID 70400): the build accepts it. The parts of the files that are read
  are the same as in the GOG version. A complete run with a Steam folder has not
  been tested yet.
- Japanese version and other versions: not supported.

**A computer** with Windows 10 or 11, macOS or Linux, and about 3 GB of free
space. The build on Windows is new and was **not yet tried on a real Windows
PC**.

**Programs:**

| Program | Version | Needed for |
|---|---|---|
| VitaSDK | 2026.08, compiler of 25 August 2026, libraries of 18 November 2026. This is the supported version; others were not tried | the compiler and libraries for the Vita |
| CMake | 3.19 or newer | the build |
| Ninja (on macOS and Linux also Make) | any | the build |
| Python | 3.9 or newer, no extra packages | preparing the game data |
| Git | any | getting this repository and, on macOS and Linux, VitaSDK. On Windows you can download the repository as a ZIP file instead |
| FFmpeg | any recent; 6.1 was used | the opening movie only |

Without FFmpeg everything works, but the game has no opening movie.

## 2. Install the programs

**The build does this for you.** It looks at what is already there, shows a list of what
is missing, asks, and then installs it. To do only this part, run `./setup.sh`, or
double-click `setup.bat` on Windows.

| It installs | With | Where |
|---|---|---|
| Python, CMake, Ninja, FFmpeg | `winget` on Windows, Homebrew on macOS, `apt-get` on Debian and Ubuntu | the usual place of the system |
| PowerShell 7 (Windows only) | `winget` | the usual place; only the VitaSDK installer needs it |
| VitaSDK 2026.08 with its libraries, about 0.5 GB, always exactly the tested version | its own official installer | `C:\vitasdk` on Windows, the folder `vitasdk` in your home folder on macOS and Linux |

- On a Mac without Homebrew it offers to start the official Homebrew installer first.
- Your computer can ask for your password or for permission. That is the package manager.
- If a download breaks off, run the same command again. Finished parts are kept.
- FFmpeg is only for the opening movie. To leave it out, add `--no-movie` (Windows: `-NoMovie`).
- To install without the question, add `--yes` (Windows: `-Yes`).
- To remove VitaSDK later, delete its folder.

A VitaSDK that is already on your computer is used as it is. If it is not the tested
version, the build tells you.

The setup was tried on a Mac: it installed VitaSDK, and the program built with it is the
same, byte for byte, as the tested one. On **Windows** and **Linux** the setup was not yet
tried on a real computer.

The rest of this section is only for
people who want to install everything by hand. By hand you get the newest libraries of
VitaSDK 2026.08, which can be a little newer than the tested ones.

### By hand: Windows

These steps are for the normal Windows, without WSL. They follow the official
instructions of the tools, but nobody has tried them on a real Windows PC with
this repository yet. If something does not work, please report it with the text
of the window.

1. Open **PowerShell** from the Start menu and run these lines one after the
   other. Say yes if Windows asks for permission.

   ```powershell
   winget install -e --id Python.Python.3.13
   winget install -e --id Kitware.CMake
   winget install -e --id Ninja-build.Ninja
   winget install -e --id Gyan.FFmpeg
   winget install -e --id Microsoft.PowerShell
   ```

   The last one is PowerShell 7. Only the VitaSDK installer needs it. FFmpeg is
   only for the opening movie.

2. Close the window and open a new one, so that it finds the new programs. Then
   install VitaSDK. The folder `C:\vitasdk` must not exist yet.

   ```powershell
   curl.exe -L -o "$env:TEMP\vitasdk.ps1" https://raw.githubusercontent.com/vitasdk/vdpm/master/bootstrap-vitasdk.ps1
   pwsh -ExecutionPolicy Bypass -File "$env:TEMP\vitasdk.ps1" -InstallDirectory C:\vitasdk
   $env:VITASDK = 'C:\vitasdk'
   C:\vitasdk\bin\vdpm.exe install zlib bzip2 libpng libjpeg-turbo freetype sdl2 libvita2d
   ```

   The build finds VitaSDK in `C:\vitasdk` by itself. If you put it in another
   folder, set the environment variable `VITASDK` to that folder.

3. Get this repository: on its GitHub page choose **Code**, **Download ZIP**, and
   unpack it into a short path, for example `C:\Recettear-Vita`.

Go on with [Build](#3-build).

If you prefer Linux tools, or if the steps above do not work, use WSL2: run
`wsl --install` in PowerShell as administrator, restart, open **Ubuntu** from the
Start menu, and follow the Debian and Ubuntu steps there. Your Windows drives
are under `/mnt`. For example, `C:\GOG Games\Recettear` is
`/mnt/c/GOG Games/Recettear`.

### By hand: macOS

Install [Homebrew](https://brew.sh). Its installer also adds Apple's command line
tools, which are needed. Then:

```sh
brew install cmake ninja python git wget ffmpeg
```

### By hand: Debian and Ubuntu

```sh
sudo apt-get update
sudo apt-get install make cmake ninja-build python3 git curl bzip2 ffmpeg
```

### By hand: VitaSDK on macOS, Debian and Ubuntu

These are the steps from [vitasdk.org](https://vitasdk.org). Look there if
something has changed.

```sh
export VITASDK=/usr/local/vitasdk
export PATH="$VITASDK/bin:$PATH"

git clone https://github.com/vitasdk/vdpm
cd vdpm
./bootstrap-vitasdk.sh
vdpm install zlib bzip2 libpng libjpeg-turbo freetype sdl2 libvita2d
```

Add the two `export` lines to your shell settings too (`~/.zshrc` on macOS,
`~/.bashrc` on Ubuntu). Otherwise the next terminal window does not find
VitaSDK.

Check it:

```sh
arm-vita-eabi-gcc --version
```

## 3. Build

On macOS and Linux, in the folder of this repository:

```sh
./build.sh "$HOME/Games/Recettear"
```

The part in quotation marks is only an example. Put the folder there that contains
your `recettear.exe`. On macOS you can type `./build.sh ` and drag the folder into the
terminal window.

On Windows, double-click `build.bat` in the folder of this repository and give
the game folder when it asks. Or in PowerShell or the Command Prompt:

```powershell
.\build.bat "C:\GOG Games\Recettear"
```

Keep the quotation marks if the path contains spaces.
Windows may show a warning before it starts `build.bat`, because the file was
downloaded.

The result is in `out/`:

| | |
|---|---|
| `out/Recettear-Vita.vpk` | the program, about 2.5 MB |
| `out/data/VSBT00001/` | the game data for the Vita, about 770 MB (590 MB without the movie) |

Go on with [copying it to the Vita](INSTALL.md#3-copy-both-to-the-vita).

Please do not share `out/`. It contains data of your game copy.

You can run the command again at any time. Finished parts are kept.

### Other ways to run it

The normal command makes two things: the **program** (a VPK file) and the **game
data** (a folder). These options do less, or one step more:

| You want to | macOS, Linux | Windows |
|---|---|---|
| Make both and copy them to the Vita over Wi-Fi | `./build.sh --install 192.168.1.20 "GAME FOLDER"` | `.\build.bat -Install 192.168.1.20 "GAME FOLDER"` |
| Make only the game data. For example, the program is already on the Vita, but a sound file is missing. Works without VitaSDK | `./prepare.sh "GAME FOLDER"` | `.\prepare.bat "GAME FOLDER"` |
| Make only the program. For example, you changed the code and the data is already on the Vita. Works without the game, but then the bubble has no picture | `./build.sh --vpk-only` | `.\build.bat -VpkOnly` |

`GAME FOLDER` is the folder that contains `recettear.exe`.

`192.168.1.20` is an example of the **address of the Vita** in your home network. To
see yours, open VitaShell and press SELECT with FTP chosen. It shows something like
`ftp://192.168.1.20:1337`. Leave this screen open while the computer copies. The
address can be different the next day.

| Extra option |                             |
| ------------ | --------------------------- |
| `--no-movie` | leave out the opening movie |
| `--jobs N`   | use only N processor cores  |
| `--yes`      | install missing tools without asking |
| `--help`     | show all options            |

On Windows these are `-NoMovie`, `-Jobs N`, `-Yes` and `-Help`.

With `--install`, files that are already on the Vita with the same size are skipped,
so you can run the command again after a stop. Saves on the Vita are not touched, and
a `recet.ini` that is already there stays.

## 4. What the command does

`build.sh` and `build.bat` only look for Python and start `tools/build.py`. It does
these steps. You can also do them by hand.

1. Checks the programs and the game folder.
2. Gets [sse2neon](https://github.com/DLTcollab/sse2neon) v1.9.1, once. This
   header translates the engine's Intel math instructions to ARM. The version
   is fixed to commit `92f6de174717aef09033ad21568d5bb9e5470404`.
3. Makes the icon and the start pictures from your game copy
   (`tools/make_artwork.py`).
4. Compiles the program (`src/vita/CMakeLists.txt`), packs the VPK and checks it
   (`tools/check_vpk.py`).
5. Prepares the data folder (`tools/prepare_game.py`).
6. With `--install`: copies everything to the Vita (`tools/install_vita.py`).

The compile step by hand:

```sh
cmake -S src/vita -B build -G Ninja \
      -DSSE2NEON_DIR=/path/to/sse2neon \
      -DOPENRECET_ART_DIR=/path/to/artwork
cmake --build build
```

`OPENRECET_ART_DIR` is a folder that contains `sce_sys/`. Leave it out for a
package without pictures.

### What is in the data folder

Everything is under `ux0:data/VSBT00001/assets/` on the Vita.

| File | Comes from |
|---|---|
| `lnkdatas.bin`, `bmpdata.bin`, `bin/data*.bin` | copied (tables, pictures, texts) |
| `bin/se/`, `bgm/` | copied (voices, music) |
| `xfile/`, `xfile2/`, `ef/` | copied (3D models, effects) |
| `recettear.exe` | copied. It is not started. When a new game begins, the engine reads a few hundred bytes of it, as the original does |
| `se.pack` | sound effects, taken out of your `recettear.exe` |
| `lvab.dat` | the text of the "Level Abilities" page, taken out of your `recettear.exe` |
| `recet_op.vjm`, `recet_op.wav` | the opening movie, converted from `recet_op.wmv` |
| `recet.ini` | newly written settings file |

## 5. For developers

**No option means player build.** `cmake -S src/vita` without extra options
gives the same program as `build.sh`. Each speedup has its own `VITA_...`
option, so that it can be switched off to find an error or to measure it. All
options are explained in `src/vita/CMakeLists.txt`. If you switch one off,
others that need it are left out too.

**Measuring builds** use extra options that are off by default, for example
`VITA_DUNGEON_BENCH` (visits dungeon floors by itself) and
`VITA_DUNGEON_CAPACITY` (measures without the display limit). Never play with
such a build: the party cannot be defeated and the game is not saved. See
[Performance notes](dev/PERFORMANCE.md).

**Unit tests** run on the computer, without a Vita:

```sh
make -C tests
```

A game copy is not needed. Tests that read original files are skipped, unless
you add `OPENRECET_GAME_DIR=/path/to/Recettear`. On a computer with an ARM
processor (for example a Mac with an M chip) the tests need `sse2neon.h`. If it
is not found, add `SSE2NEON_DIR=/path/to/sse2neon`.

**Shaders.** The GPU programs are included in compiled form
(`src/vita/*_gxp.h`), so no shader compiler is needed for the build or on the
Vita. Changing a shader does need a compiler for the Vita's GPU.

## If the build fails

The script stops with a message that says what to do. The full text of the
compiler is in `out/build.log`.

| Message | What to do |
|---|---|
| `VitaSDK, the compiler for the Vita`, or `Set the VITASDK environment variable` | Set `VITASDK` and `PATH` as in step 2, in the same terminal window |
| `VitaSDK libraries: ...` | Run the `vdpm install ...` line that is shown |
| `Set SSE2NEON_DIR to the sse2neon v1.9.1 checkout` | You ran CMake by hand. Give it `-DSSE2NEON_DIR=...` |
| `Python is missing` on Windows, although it is installed | Open a new window and try again |
| `Working in C:\ProgramData\recettear-vita-build` | Not an error. The path of the repository is long or has special letters, so the compiler works in another folder. The result is still in `out\` |
| The game folder is refused | Give the folder that contains `recettear.exe`, and use the English version |
| `Could not download sse2neon` | Check the internet connection and try again |
