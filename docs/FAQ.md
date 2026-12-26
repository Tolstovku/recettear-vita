# Questions and problems

## The game does not start

**The screen stays black or the game closes at once.** Most often the data
folder is missing or in the wrong place. This file must exist on the Vita:

```
ux0:data/VSBT00001/assets/lnkdatas.bin
```

Common mistakes:

- The folder was copied one level too deep
  (`ux0:data/VSBT00001/VSBT00001/assets/...`).
- The copy over FTP stopped in the middle. Copy the folder again over the old
  one.
- The original game folder was copied instead of `out/data/VSBT00001`, the folder that
  `prepare` makes.

**The log tells you more.** The game writes `ux0:data/VSBT00001/startup.jsonl`.
Open it in VitaShell and go to the end. A line with `"event":"failed"` names the
step that went wrong:

| `stage` | Meaning |
|---|---|
| `archives` | `lnkdatas.bin`, `bmpdata.bin` or a file in `assets/bin/` is missing or damaged |
| `font`, `texture` | a picture could not be loaded; copy the data again |
| `controller`, `video`, `surface shader` | something in the program or the system; please report it with the log |

**The Vita shows an error like C2-12828-1.** The program crashed. If it happens
again at the same place, please open an issue with the log.

## Sound

**No sound at all.** `assets/se.pack` is missing. It is made from your
`recettear.exe`. Make the data again with `prepare` and copy it to the Vita:
[Installing](INSTALL.md#2-make-the-game-data-with-prepare).

**No voices** or **no music:** the folder `assets/bin/se` or `assets/bgm` is
missing or incomplete.

**Too loud or too quiet:** use the options in the title menu or the pause menu.
The first start uses sound 9, music 5, voice 9, as on the PC. The volume lines
in `recet.ini` have no effect.

## The opening movie does not play

The movie must be converted when the data is made. This needs FFmpeg on the
computer. Run `prepare` [again](INSTALL.md#2-make-the-game-data-with-prepare), let it install FFmpeg, and copy
`recet_op.vjm` and `recet_op.wav` to `ux0:data/VSBT00001/assets/`. The game
works without the movie.

## Which PC version do I need?

The English one, from GOG or Steam. The GOG version was used for all tests. The
Steam version has the same data. Its program file is protected, but the parts
that are read are not. The Japanese version does not work.

## Is there a finished VPK?

Yes, on the [release page](https://github.com/Tolstovku/recettear-vita/releases/latest). The data folder is
the game itself. It must not be shared, so everybody makes it from their own copy with
`prepare.bat` or `prepare.sh`.

## Do I need build.bat, setup.bat or VitaSDK?

No. They are for developers who want to change the program. To play, install the finished
VPK and run `prepare.bat` (Windows) or `prepare.sh` (macOS, Linux). If your ZIP has no `prepare`
file, it is an old one: download it again.

## Can I use my PC save?

Yes. The file `save.dat` has the same layout. See
[Installing](INSTALL.md#saved-games). Make a backup first.

## Where are my saves? Are they safe in an update?

In `ux0:data/VSBT00001/`, outside the program. An update does not touch them.
Deleting the bubble also leaves them. Deleting the folder `ux0:data/VSBT00001`
removes them.

## Why are there black bars on some screens?

The game was made for 4:3 screens. The 3D places are drawn wider here. Title,
town, guilds and many story scenes are painted pictures in 4:3, and there is
nothing to show at the sides. Stretching them would look wrong.

## Can I see the frame rate?

Yes. Write `dispfps=0` in the section `[setup]` of `assets/recet.ini`. The
number is right: in this game 0 means "show". `dispfps=1` hides it. If you see the frame rate and do not want
it, `recet.ini` is probably missing.

## Do I need to overclock?

No. The speed was measured at the normal clock speed. The program does not
change it.

## The Level Abilities page says "List not installed"

`assets/lvab.dat` is missing. Make the data again with `prepare`, as described
above for the sound.

## Does it run in an emulator?

It is made and tested for the real console. An emulator can help with
development, but its speed says nothing about the Vita.

## I found a bug

Please open an issue. Describe what you did, where you were in the game, and
what happened. Useful files are a screenshot and `startup.jsonl`. Look at
[Known issues](dev/KNOWN_ISSUES.md) first. Please do not attach files of the
game.
