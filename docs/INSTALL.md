# Installing on the Vita

You need two things: the program (`Recettear-Vita.vpk` from the
[newest release](https://github.com/Tolstovku/recettear-vita/releases/latest)) and the game data, which
you make from your own PC copy: [Quick start](../README.md#quick-start). If you built the program
yourself, it is `out/Recettear-Vita.vpk`.

## What the Vita needs

- **A PS Vita that can run homebrew.** If yours cannot yet, follow
  [vita.hacks.guide](https://vita.hacks.guide). The guide depends on the
  system software of your Vita. The port itself does not use anything that
  belongs to one version only.
- **[VitaShell](https://github.com/TheOfficialFloW/VitaShell)**, to copy and
  install.
- **About 850 MB free** on `ux0:` (usually the memory card): 770 MB of game
  data, the rest for saves and the program.

Not needed: extra plugins, `libshacccg.suprx` or overclocking.

Tested on system software 3.65 with VitaShell 2.02. PlayStation TV, other system
software and the HENkaku setting "Enable unsafe homebrew" turned off were not
tested. All versions: [Tested with](../README.md#tested-with).

## Install

1. Start VitaShell. Press **START** and look at "SELECT button": it can be FTP
   or USB. Choose one, close the menu and press **SELECT**.
2. Connect from the computer:
   - **FTP:** VitaShell shows the address of your Vita, for example
     `ftp://192.168.1.20:1337`. Yours has other numbers. Open it with an FTP
     program, for example FileZilla. The Vita and the computer must be in the same
     network.
   - **USB:** connect the cable. The memory card of the Vita appears as a drive.
     This is faster. The drive itself is `ux0:`.
3. Copy the folder `out/data/VSBT00001` into `ux0:data/`. This takes a while.
   Afterwards this file must exist:
   `ux0:data/VSBT00001/assets/lnkdatas.bin`
4. Copy `Recettear-Vita.vpk` into `ux0:data/`.
5. End the connection in VitaShell. Go to
   `ux0:data/Recettear-Vita.vpk`, press **Cross** and confirm the installation.
   VitaShell then warns that the package "requests extended permissions".
   This is normal here: it looks at the system libraries a program uses. Press
   **Cross** again.
6. Start the **Recettear** bubble on the home screen.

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
