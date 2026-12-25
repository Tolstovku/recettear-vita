# Performance notes

What made the port fast, what did not help, and how to measure. Times are in
milliseconds. At 60 pictures per second there are 16.7 ms for each picture.

## Where it started, where it is

The first version that ran on a Vita reached about 10 pictures per second in
the shop and 12 in the Hall of Trials. Now both are held at the display limit of
60.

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

The 15 slowest places:

| Place | On the display | Without limit |
|---|---|---|
| Lapis Ruins 34F | 59.5 | 59.7 |
| Jade Way 13F | 59.8 | 60.5 |
| Lapis Ruins 75F (monster crowd) | 59.3 | 62.6 |
| Lapis Ruins 28F | 58.7 | 68.8 |
| Amber Garden 20F (boss) | 54.9 | 69.1 |
| Lapis Ruins 26F | 59.8 | 70.4 |
| Lapis Ruins 85F (monster crowd) | 59.8 | 70.9 |
| Lapis Ruins 27F | 59.8 | 71.2 |
| Lapis Ruins 72F | 59.8 | 71.5 |
| Lapis Ruins 45F (monster crowd) | 59.8 | 71.6 |
| Amber Garden 28F | 59.7 | 72.3 |
| Lapis Ruins 20F (boss) | 59.8 | 72.5 |
| Lapis Ruins 73F | 59.8 | 73.6 |
| Lapis Ruins 100F (boss) | 59.9 | 73.6 |
| Boss Rush 50F (boss) | 59.8 | 74.1 |

Every floor: [fps.csv](fps.csv).

<!-- /FPS TABLE -->

## What helped

Most important first.

| Change | Effect | Where |
|---|---|---|
| Two pictures in flight | 38-48 to 58-75 pictures per second | `vita/frame_pipeline.c` |
| Keep the lit colours of static geometry; GPU transformation | large; the room was mostly CPU work | `vita/surface_prep.h`, `vita/fast_hall.h`, `vita/surface_gpu.h` |
| Shaders without `discard`, no blending for opaque parts | the GPU skips hidden pixels | `vita/surface_opaque.h`, `vita/surface_nodiscard.h` |
| Less filling: water, light rays, HUD | more than 4 ms on some floors | `vita/fillcut.h`, `vita/gpu_late_cut.c` |
| Vertex work on the two other cores | several ms on full floors | `vita/vert_jobs.c` |
| Near-plane cutting on those cores | removes peaks when the camera is close to a wall | `vita/near_jobs.h`, `vita/near_fast.h` |
| Faster search in the map collision | 5 to 11 times faster, same results | `map_collision.c` |
| Cache of model poses | the large golem boss: 41.6 to 117 | `model_anchor.c` |
| Reading models with the floor | removed a stop of 6.8 seconds on Lapis Ruins 100F | same |
| Talk portraits in CDRAM | selling: 45 to 59 | `vita/portrait_fast.c` |
| Pause pictures out of CDRAM | 24 MiB of fast memory for the scenes | `vita/pause_phycont.c` |
| Sound effects decoded early, kept as mono | no stops at the first use | `vita/effects.c` |

## What did not help

Please read this before you try it again.

| Idea | Result |
|---|---|
| Two render targets, so that the GPU overlaps pictures | pictures already overlapped; no change |
| Character sprites on a second core | saves only 0.2 to 0.3 ms |
| Leave out triangles whose blending changes nothing | not one triangle was found in any dungeon |
| Draw less of the HUD | no measurable gain |
| 3D textures and vertices in CDRAM | 1.5 to 2 ms before the pipeline, nothing worth it after; one dungeon got slower |
| A larger colour cache for the shop | the cache was never full |
| Skip the early preparation of the shop | slower |
| Fix the main thread to one core | no effect |
| Merge the draws of effects | could change the order of transparent things; rejected |

## How to measure

Measuring builds need extra CMake options. They are **off** by default.

- `VITA_DUNGEON_BENCH` goes from floor to floor by itself and lets the party fight.
  The party cannot be defeated, nothing is saved, and random numbers start from
  a fixed value. Never use such a build to play.
- `VITA_BENCH_BOSS` and `VITA_BENCH_SPECIAL` add the boss floors and Boss Rush.
  `VITA_BENCH_HALL` or `VITA_BENCH_SHOP` measures the Hall of Trials or the shop
  instead.
- `VITA_DUNGEON_CAPACITY` also measures each place without the display limit.
- `VITA_PERF_TEXT` shows the times of the parts of a picture on the screen.
- `VITA_FPS_PROFILE`, `VITA_SHARED_PROFILE`, `VITA_SIM_COST` and
  `VITA_MEM_TRACE` record where time and memory go.

Results are written to the log `ux0:data/VSBT00001/startup.jsonl`, one JSON
object per line.

Rules that make numbers comparable:

1. **Only a real Vita counts.** An emulator shows whether the picture is right,
   never how fast it is.
2. **Measure without the display limit.** At 60 you cannot see whether 0.1 ms
   or 8 ms are left. Our bar is about 65 without the limit.
3. **Same floor, same random start, same place.** Floor layouts are random.
4. **Expect 0.2 to 2.6 pictures per second of difference** between two equal
   runs. Repeat before you believe a small gain.
5. **Change one option at a time.** Compare with a build made on the same day.
6. **Look at the picture too.** A fast build that draws less is not a success.
7. **The deepest floor is not the heaviest.** Room layout and number of enemies
   count more.

## Traps

- **Never wait in a loop for another thread.** The main thread has the higher
  priority. If the worker is on the same core it never runs, and the game
  hangs. Use a semaphore or an event flag.
- **`sceKernelStartThread` copies its argument.** Pass size and address of the
  data. With size 0 the thread gets NULL.
- **Do not read from memory that is mapped uncached** (vertex buffers, CDRAM).
  Reading is many times slower than writing. Keep a normal copy.
- **CDRAM runs out silently.** See [Architecture](ARCHITECTURE.md#memory).
- **Do not free or overwrite what the GPU still reads.** With two pictures in
  flight, "after this picture" is too early.
- **Linear textures need a row length that is a multiple of 8 pixels.**
- **Drawing with a changed vertex bank inside an open scene** gives wrong pictures,
  often only after the pause menu. Change banks only at the frame start.
- **A mistake in GPU commands is often silent.** Check the return values
  while developing.
