# For AI coding agents

Short orientation. Read this first, then the file for your task.

## What this is

Recettear-Vita is a PS Vita port of OpenRecet, a C reimplementation of the engine of the PC game
Recettear. `src/*.c` is the engine, `src/vita/` is the console layer.

## The contract

**The game rules must stay identical to the original program.** Same results, same
order of random draws, same rounding, same save file. Speed, memory use and
drawing technique may change. A result may not.

- Before you change an engine file, find the original address in the comments
  and understand why the code is as it is. Strange code is often strange in the
  original too.
- Do not "clean up" float expressions, casts, table sizes or the order of
  calls.
- Work once per game step stays once per game step, not once per picture.
- A speedup needs a proof that the result is the same, and the exact old path
  when the proof fails.

## Build and test

```sh
make -C tests                           # unit tests, no Vita needed
./setup.sh                              # install the build tools (asks first)
./build.sh --vpk-only                   # compile the program, no game copy needed
./build.sh "/path/to/Recettear"         # program and data
./prepare.sh "/path/to/Recettear"       # only the data; this is what players use
python3 tools/pack_release.py 1.0       # the ZIP for players: only prepare, no build files
```

`cmake -S src/vita` without options is the player build. Options that start with
`VITA_` are listed in `src/vita/CMakeLists.txt`. Builds with
`VITA_DUNGEON_BENCH` never save and the party cannot be defeated: only for
measuring.

A build that compiles proves little. Speed and picture can only be judged on a
real Vita. Say clearly what you did not test.

## Where to read

| Task | File |
|---|---|
| How it works, threads, memory | `docs/dev/ARCHITECTURE.md` |
| Speed: what was tried, how to measure | `docs/dev/PERFORMANCE.md` |
| How the rules were checked | `docs/dev/VERIFICATION.md` |
| What differs from OpenRecet | `docs/dev/CHANGES_FROM_UPSTREAM.md` |
| Open problems | `docs/dev/KNOWN_ISSUES.md` |
| Main loop | `src/vita/main.c` |
| 3D room and characters | `src/vita/room.c` |
| 2D, HUD, texts | `src/vita/quad.c` |
| Two pictures in flight | `src/vita/frame_pipeline.c` |
| Sound | `src/vita/effects.c`, `src/music.c` |
| Buttons | `src/vita/input_vita.c`, `src/button_hint.c` |
| File formats, original program | the `docs/` folder of upstream OpenRecet |

## Traps

1. The GPU still reads the last picture while you record the next. Never write
   to or free memory it may use.
2. libvita2d puts pictures into slow memory without a message when graphics
   memory is full.
3. Never poll in a loop for another thread. Use a semaphore.
4. `-ffast-math` and fused multiply-add change game results.
5. One original variable must be one variable here. Two copies of the same
   address caused real bugs. Search for the address before you add a global.
6. 2D coordinates are 640x480 units, not pixels.
7. A widescreen change may touch what is drawn, never what is simulated.
8. Reading memory that is mapped for the GPU is very slow.

## Never commit

Files of the game or anything made from them (`out/`, icons, packages), saves,
logs, personal paths, network addresses, keys.
