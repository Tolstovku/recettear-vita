#ifndef OPENRECET_VITA_EFFECTS_H
#define OPENRECET_VITA_EFFECTS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* Takes ownership of file even on failure. */
bool vita_music_play(FILE *file, bool loop);

/* Path-based music request: with VITA_ASYNC_MUSIC the reader thread opens the
 * file through the installed opener (no main-thread card fopen on track
 * swaps); without the thread the opener runs synchronously and delegates to
 * vita_music_play().  OPENRECET_NO_MUSIC_PATH_ASYNC restores caller-thread
 * open (main.c legacy order). */
typedef FILE *(*vita_music_opener)(const char *path);
void vita_music_set_opener(vita_music_opener opener);
bool vita_music_play_path(const char *path, bool loop);
bool vita_music_pump(void);
void vita_music_stop(void);
void vita_music_gain(int32_t centibel);

#if defined(VITA_ASYNC_MUSIC)
/* Diagnostic getters for the async music reader. underrun_frames counts
 * output frames whose callback wanted music while a track was active but
 * found the ring empty; buffered_frames is the current ring occupancy. */
uint64_t vita_music_underrun_frames(void);
uint32_t vita_music_buffered_frames(void);
#endif

typedef FILE *(*vita_voice_opener)(const char *path);
void vita_voice_set_opener(vita_voice_opener opener);
/* With VITA_ASYNC_VOICE this returns true once the request is queued
 * (the clip may still fail to open/decode on the loader thread); callers
 * ignore the result.  Without it, true means the clip decoded and was
 * published. */
bool vita_voice_play(const char *path, int32_t centibel);
/* Stops the filename voice and cancels one that is still loading. */
void vita_voice_stop(void);

bool vita_effects_open(const char *pack_path);
bool vita_effects_play(int slot, int32_t centibel);
void vita_effects_close(void);

#if defined(VITA_SE_MONO_CACHE) && VITA_SE_MONO_CACHE && defined(VITA_SE_PREDECODE)
/* SE cache-miss conversions performed on the calling (main) thread.
 * Exposed as a function so benchmark summaries can read it without
 * touching dungeon_bench.c. */
uint64_t vita_effects_main_thread_conversions(void);
#endif

#endif
