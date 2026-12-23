# Architecture

How the program works, for people who want to change it. File names are relative
to `src/`.

## Overview

The program has two layers.

- **The engine** (`src/*.c`) comes from OpenRecet: plain C functions that do what the
  functions of the original program do, with the same data layout. Comments give
  the original address, for example `FUN_0048670f` or `0x487f6a`. This layer
  decides everything about the game: movement, fights, prices, random numbers,
  saves.
- **The Vita layer** (`src/vita/`) replaces Windows and Direct3D: main loop,
  renderer (GXM through libvita2d), sound (SDL2), buttons, files, loading.

The original was a 32-bit program. The engine keeps its 4-byte pointers and
little-endian layout. The Vita has both, so it fits without conversion.

**The contract:** the Vita layer may change how fast something is computed or
drawn. It may not change a result of the game rules, not even the last bit of a
number or the order of random draws.

## Math

The original used the x87 unit and SSE. SSE code goes through `sse2neon`. Where
x87 kept more precision, the engine rounds at the same places as the original
(helpers such as `spill32`). For this reason the build uses
`-ffp-contract=off`: a fused multiply-add would change results. `-ffast-math`
must never be used.

## Main loop

`vita/main.c` contains `main()` and the frame loop. One picture goes through
these steps:

1. **Frame begin** (`vita/frame_pipeline.c`): wait until the GPU has finished
   the picture that used the same buffers two pictures ago.
2. **Buttons** (`vita/input_vita.c`): read once per picture. A press is
   remembered until the next game step, so that a short tap is never lost.
3. **Game steps** (`vita/timing_adapter.c`): 60 steps per second of real time.
   Usually one step per picture; two if the last picture was slow; none if the
   picture came early. At most four are caught up; the rest is dropped. One step
   is: buttons, `sim_step_a()`, `music_step_default()`.
4. **Loading**, if a step asked for a new scene. It runs between two pictures.
5. **Room preparation**, then the 3D room (`vita/room.c`).
6. **2D layer**: HUD, menus, talk pictures, texts (`vita/quad.c`).
7. **Overlays**: blur behind the pause menu, fades, "Now Loading"
   (`vita/backdrop.c`).
8. **Submit and swap.**

Things that the original did once per *drawn picture* are done here once per
*game step*. Otherwise they would run at the wrong speed when a picture is late.

## Two pictures in flight

The CPU records picture N while the GPU still draws picture N-1. This is the
most important speedup. It needs strict rules:

- Everything the CPU writes and the GPU reads exists twice (selected by even or
  odd picture number), or is new memory that was never submitted.
- Such memory is freed only through a queue that waits for the picture that
  used it last.
- Waiting uses GPU notifications (`sceGxmNotificationWait`), never a loop that
  polls.
- Loading, opening the pause menu, screen captures and scene changes first wait
  for the GPU to finish everything. Overlap starts again by itself.

If you add a texture or a buffer, decide first which of these cases it is.

## Threads

| Thread | Work |
|---|---|
| main | game steps, recording of all GPU commands |
| `OpenRecetVertJobs`, two of them, on the two other cores | vertex work for the room: light, transformation, near-plane cutting |
| `OpenRecetPause`, `OpenRecetPausePre` | read and decode the pause menu pictures early |
| `MusicReader` | reads music from the memory card into a ring buffer of 96 KiB (about half a second) |
| `VoiceLoader` | reads and decodes voices |
| `SePredecode` | decodes sound effects in the background, at most 8 MiB |
| `OpenRecetAsyncLog` | writes the log |
| SDL audio callback | mixes 48 kHz stereo |

The game rules run on the main thread only. The vertex threads get copies of
everything that can change. The main thread joins them before the scene ends and
before any memory they read is reused.

## Memory

| Pool | Size | Used for |
|---|---|---|
| Graphics memory (CDRAM) | 112 MiB | screen buffers, 2D pictures, character sheets |
| Physically continuous memory | 26 MiB | large pictures of the pause menu (`vita/pause_phycont.c`) |
| Ordinary memory | the rest | 96 MiB heap, 3D textures, vertex buffers |

Facts that cost time to find:

- libvita2d takes CDRAM first and, **without any message**, ordinary memory
  when CDRAM is full. The GPU reads a normal (linear, 32-bit) picture there much more
  slowly: about 3.5 to 6.5 ms for a full 4:3 picture.
- On dungeon floors CDRAM is full. This is normal.
- 3D textures are in ordinary memory on purpose, in swizzled order with
  mipmaps. In this form the GPU reads them well from there.
- The two large talk portraits are copied into three CDRAM blocks of 1 MiB that
  are reserved at the start (`vita/portrait_fast.c`).
- CDRAM blocks are allocated in steps of 256 KiB, the continuous memory in
  steps of 1 MiB.
- Ordinary memory left free, measured: title 86 MiB, shop 76, dungeon floors 18
  to 64.

`vita/scene_cache.c` keeps pictures that are used by more than one scene, and up
to 8 MiB of unused ones, so that going back is quick.

## Drawing the room

`vita/room.c` is the largest file of the Vita layer. The original computes the
light for each vertex on the CPU. The results must look the same, so the port
keeps the formula but avoids repeating it:

- **Cache of lit colours** (`surface_prep.h`, `fast_hall.h`): static floor
  parts are lit once. When only the light pulses, the part that depends on
  geometry is kept (`light_geom.h`).
- **GPU transformation** (`surface_gpu.h`): for parts that are proved to be in
  front of the camera, the GPU does transformation and fog. All others take the
  exact CPU path.
- **Opaque programs** (`surface_opaque.h`, `surface_nodiscard.h`): where every
  texel is proved to be opaque, or where a transparent texel changes nothing, a
  shader without `discard` and without blending is used. Only then can the GPU
  skip hidden pixels.
- **Batches** (`stage_batch.h`, `blend_batch.h`, `quad_batch.h`): neighbouring
  draws with the same state become one. The order never changes.
- **Culling** (`dungeon_group_cull.h`): groups that are proved to be outside
  the picture are left out.
- **Near-plane cutting** (`near_jobs.h`, `near_fast.h`): the few triangles that
  cross the camera plane are cut on the worker threads.

The pattern is always the same: a cheap *proof*, and the unchanged exact path if
the proof fails.

Shaders are in the repository in compiled form (`vita/*_gxp.h`).

## Widescreen

The original picture is 640x480. On the Vita this is 725x544 in the middle, with
117 pixels free on each side. In wide mode the vertical angle of view stays the
same and the sides are filled with more of the room: 1.32 times the width.

- `vita/main.c` decides for each picture whether it is wide. It is wide in the
  shop and in dungeons, also while customers are served and while a story scene
  runs over the live shop. It is 4:3 as soon as a painted 640x480 picture is on
  the screen, and in all other scenes.
- `vita/wide_world.c` widens only limits used for *drawing* (what may be left
  out). The game rules do not know about it. Enemies wake up, appear and move
  exactly as in 4:3.
- `vita/wide_corner_hud.c` moves the corner groups of the HUD outwards. Menus
  stay in the middle.

Coordinates: 2D code uses 640x480. One unit is 1.133 pixels. A wide picture
reaches from about x = -103.5 to 743.5.

## Files and loading

`storage.c` reads the game's archives (`lnkdatas.bin`, `bmpdata.bin`,
`bin/data*.bin`). `worker_load.c` keeps the original's load table for each
scene. On the Vita the load itself runs on the main thread between two pictures.
Models and their animations are read with the floor, so that the first
appearance of an enemy does not stop the game.

Paths are defined in `vita/main.c`: `ux0:data/VSBT00001` for saves and the log,
`assets/` below it for the game data.

**Saves** (`save_io.c`): the file image is the one of the PC version,
18,838,832 bytes. The new file is written as `.next` first, and the last one is
kept as `.prev`. A damaged or incomplete file is refused and the next copy is
tried.

## Sound

`vita/effects.c` is the mixer. As in the original, one effect plays once at a time
(a new start restarts it) and one voice speaks at a time. Effects come from
`se.pack`, voices and music from files. Mono effects are kept as mono and doubled
while mixing, which halves their memory.

## Buttons in texts

`button_hint.c` finds the button that belongs to an action from the current
key settings, and replaces "Button 1" and similar words when a text is drawn.
Hints painted into pictures are corrected in memory after loading. The data
files stay unchanged.
