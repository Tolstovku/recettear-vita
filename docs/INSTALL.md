# Installing

You install the finished program on the Vita, make the game data on your computer with
`prepare`, and copy the data to the Vita. You do not have to build anything.

## What you need

- **A PS Vita that can run homebrew.** If yours cannot yet, follow
  [vita.hacks.guide](https://vita.hacks.guide). The guide depends on the
  system software of your Vita. The port itself does not use anything that
  belongs to one version only.
- **[VitaShell](https://github.com/TheOfficialFloW/VitaShell)**, to copy and
  install.
- **About 850 MB free** on `ux0:` (usually the memory card): 770 MB of game
  data, the rest for saves and the program.
- **Your own copy of the English PC version** (GOG or Steam), installed on the
  computer or unpacked. The Japanese version does not work. The GOG version is a
  Windows installer: on macOS or Linux unpack it first, for example with
  `innoextract`, or copy the installed folder from a Windows computer.
- **A computer** with Windows 10 or 11, macOS or Linux, and about 1 GB free.
  `prepare.bat` was not yet tried on a real Windows PC.

Not needed: extra plugins, `libshacccg.suprx` or overclocking.

Tested on system software 3.65 with VitaShell 2.02. PlayStation TV, other system
software and the HENkaku setting "Enable unsafe homebrew" turned off were not
tested. All versions: [Tested with](../README.md#tested-with).

## 1. Download

From the [newest release](https://github.com/Tolstovku/recettear-vita/releases/latest) take:

- `Recettear-Vita.vpk`, the program for the Vita
- `Recettear-Vita-1.0.zip`, which contains `prepare`

You do not need the two "Source code" files. They are for developers.

## 2. Make the game data with prepare

Unpack the ZIP on your computer.

**Windows:** double-click `prepare.bat`. If Windows shows a
warning because the file was downloaded, choose "Run", or "More info" and then "Run anyway".

**macOS, Linux:** open a terminal in the unpacked folder and run:

```sh
./prepare.sh "/path/to/Recettear"
```

Then:

1. If Python is missing, Windows offers to install it. On macOS and Linux it says
   where to get it.
2. Give the folder of your PC game, the one with `recettear.exe`. You can drag the
   folder into the window. It is only read, never changed.
3. If FFmpeg is missing, it asks to install it. FFmpeg is only needed for the opening
   movie. Answer `n` to leave the movie out.

At the end you have the folder `out/data/VSBT00001`. With the movie it has about
770 MB, without it about 590 MB. You can run `prepare` again at any time: finished
parts are kept.

| Option | Windows | |
|---|---|---|
| `--no-movie` | `-NoMovie` | leave out the opening movie; FFmpeg is not needed |
| `--install 192.168.1.20` | `-Install 192.168.1.20` | also copy the data to the Vita over Wi-Fi, see below |
| `--yes` | `-Yes` | install what is missing without asking |
| `--help` | `-Help` | show all options |

## 3. Copy both to the Vita

1. Start VitaShell. Press **START** and look at "SELECT button": it can be FTP
   or USB. Choose one, close the menu and press **SELECT**.
2. Connect from the computer:
   - **USB:** connect the cable. The memory card of the Vita appears as a drive.
     This is faster. The drive itself is `ux0:`.
   - **FTP:** VitaShell shows the address of your Vita, for example
     `ftp://192.168.1.20:1337`. Yours has other numbers. Open it with an FTP
     program, for example FileZilla. The Vita and the computer must be in the same
     network.
3. Copy the folder `out/data/VSBT00001` into `ux0:data/`. This takes a while.
   Afterwards this file must exist:
   `ux0:data/VSBT00001/assets/lnkdatas.bin`
4. Copy `Recettear-Vita.vpk` into `ux0:data/`.

**`prepare` can also copy the data over Wi-Fi.** Open FTP in VitaShell, leave that
screen open and use the numbers you see there:

```sh
./prepare.sh --install 192.168.1.20 "/path/to/Recettear"
```

```powershell
.\prepare.bat -Install 192.168.1.20 "C:\GOG Games\Recettear"
```

Files that are already on the Vita with the same size are skipped, so you can run it
again after a stop. Saves on the Vita are not touched. You still copy the VPK yourself.

## 4. Install and start

1. End the connection in VitaShell. Go to
   `ux0:data/Recettear-Vita.vpk`, press **Cross** and confirm the installation.
2. VitaShell then warns that the package "requests extended permissions".
   This is normal here: it looks at the system libraries a program uses. Press
   **Cross** again.
3. Start the **Recettear** bubble on the home screen.

You can delete the VPK file afterwards.

## Saved games

| File                           |                                  |
| ------------------------------ | -------------------------------- |
| `ux0:data/VSBT00001/save.dat`  | all your saves                   |
| `ux0:data/VSBT00001/_save.dat` | second copy, written by the game |

**Backup:** copy both files to your computer. **Restore:** copy them back while
the game is closed.

**From the PC:** the file has the same layout as the PC version's `save.dat`.
Close the game, make a backup of the files on the Vita, and copy the PC file to
`ux0:data/VSBT00001/save.dat`. Two older PC layouts are converted when they are
loaded.

## Update

Copy the new VPK to the Vita and install it over the old one.

Your saves stay, because they are not part of the program. You do not have to
copy the data folder again, unless the notes of the new version say so. If you
copy it again, copy it over the old one. Do not delete `ux0:data/VSBT00001`
first: your saves are in it. If you changed `assets/recet.ini` on the Vita, keep
a copy: the file from the computer replaces it. (`--install` keeps it.)

## Uninstall

1. Hold your finger on the bubble and delete it. The data and the saves stay.
2. To remove everything, delete the folder `ux0:data/VSBT00001` in VitaShell.
   **This also deletes your saves.**
