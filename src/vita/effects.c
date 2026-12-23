#include "effects.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL2/SDL.h>

#include "../audio_se_names.h"
#include "../se_pack.h"

/* The detail probe counts decode work without locks, so it keeps stock loading. */
#if defined(VITA_ASYNC_VOICE)
#define VOICE_LOADER 1
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#endif
#else
#define VOICE_LOADER 0
#endif

/* Async music reader and SE predecode. The detail probe stays stock. */
#if defined(VITA_ASYNC_MUSIC)
#define MUSIC_ASYNC 1
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#endif
#else
#define MUSIC_ASYNC 0
#endif
#if defined(VITA_SE_PREDECODE)
#define SE_PREDECODE 1
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#endif
#else
#define SE_PREDECODE 0
#endif
#if defined(VITA_SE_MONO_CACHE) && VITA_SE_MONO_CACHE && SE_PREDECODE
#define SE_MONO_CACHE 1
#else
#define SE_MONO_CACHE 0
#endif

enum { MIX_RATE = 48000, MIX_CHANNELS = 2, PACK_LIMIT = 8 * 1024 * 1024 };

struct voice {
    Uint8 *data;
    Uint32 bytes;
    Uint32 position;
    int volume;
#if SE_PREDECODE
    Uint32 capacity; /* SDL_malloc allocation size backing data */
#endif
#if SE_MONO_CACHE
    bool mono; /* data is 48 kHz mono S16 rather than stereo S16 */
#endif
};

#if SE_MONO_CACHE
static Uint32 voice_frame_bytes(const struct voice *voice)
{
    return voice->mono ? 2u : 4u;
}

static Uint32 voice_frames_remaining(const struct voice *voice)
{
    return (voice->bytes - voice->position) / voice_frame_bytes(voice);
}

#endif

static struct {
    SDL_AudioDeviceID device;
    bool initialized;
    Uint8 *pack;
    se_blob_t blobs[AUDIO_SE_COUNT];
    vita_voice_opener open_voice;
    /* Last slot is the independently replaced SE-B filename channel. */
    struct voice voices[AUDIO_SE_COUNT + 1];
#if SE_PREDECODE
    size_t decoded_bytes;
#endif
} effects;

#if SE_MONO_CACHE
static uint64_t main_thread_conversions;
#endif

#if MUSIC_ASYNC
/* The reader thread owns the music FILE*. The ring and playback state are
 * protected by bgm.lock; the stock fields below are used only when the
 * reader thread cannot start and vita_music_pump() falls back to the stock
 * main-thread path. Ring: 24576 source frames = 96 KiB (557 ms at 44.1 kHz,
 * 606 ms output). Refilling wakes at 8192 free frames, when 16384 frames
 * (372 ms source, 404 ms output) remain, and fills until less than one
 * 2048-frame (8 KiB) staging chunk is free. Buffers total 108 KiB (ring
 * 96 KiB + staging 8 KiB + mixing scratch 4 KiB), 236 KiB including the
 * 128 KiB reader stack. */
enum { MUSIC_FRAMES = 24576, MUSIC_STAGE_FRAMES = 2048, MUSIC_REFILL_FRAMES = 8192 };
static struct {
    /* Stock fallback fields, also the ring used by the async mixer. */
    FILE *file;
    int16_t samples[MUSIC_FRAMES][2];
    unsigned head, count, phase;
    bool eof;
    long start;
    uint32_t size, left;
    bool loop;
    int volume;
    int16_t scratch[1024][2];
    /* Async reader and request state. */
    SDL_Thread *thread;
    SDL_mutex *lock;
    SDL_sem *wake;
    bool waiting; /* reader sleeps on wake; at most one post is outstanding */
    FILE *pending_file;
    bool pending_loop;
    bool has_request;
    bool quit;
    int error_pending;     /* read lock-free by vita_music_pump */
    bool active;
    uint64_t generation;
    uint64_t underrun_frames;
    uint64_t underrun_events;
    bool primed;           /* this track has published its first chunk */
    uint64_t start_frames; /* silence between play and that first chunk */
    char pending_path[256]; /* path request for the reader thread */
    bool pending_path_set;
} bgm;
#else
/* Main thread owns the file. Only queued samples and gain are shared
 * with the mixer. Keep about 170 ms buffered across simulation stalls. */
enum { MUSIC_FRAMES = 8192 };
static struct {
    FILE *file;
    /* Native Vita and test host are little-endian. One stereo pair per frame. */
    int16_t samples[MUSIC_FRAMES][2];
    unsigned head, count, phase;
    bool eof;
    long start;
    uint32_t size, left;
    bool loop;
    int volume;
    int16_t scratch[1024][2];
} bgm;

#endif

/* Gain updates and the pump's error notice are atomic so the main thread
 * never waits on bgm.lock (which the mixer callback holds while resampling).
 * OPENRECET_NO_AUDIO_ATOMIC restores the stock locked accesses. */
static int music_volume_load(void)
{
    return __atomic_load_n(&bgm.volume, __ATOMIC_RELAXED);
}

static void music_volume_store(int volume)
{
    __atomic_store_n(&bgm.volume, volume, __ATOMIC_RELAXED);
}

#if MUSIC_ASYNC
static void music_error_store(int value)
{
    __atomic_store_n(&bgm.error_pending, value, __ATOMIC_RELEASE);
}
#endif

static vita_music_opener g_music_open;

/* Dedicated short critical-section lock for effects.voices[]/decoded_bytes
 * and the diagnostic ring.  The mixer callback takes it only around the
 * voice mixing loop, so main-thread SE/voice updates no longer wait for a
 * whole SDL audio callback (music resampling happens before this lock).
 * If creation fails, voice_lock_acquire() falls back to the stock
 * SDL_LockAudioDevice() semantics. */
static SDL_mutex *g_voice_lock;

static void voice_lock_acquire(void)
{
    if (g_voice_lock) SDL_LockMutex(g_voice_lock);
    else if (effects.device) SDL_LockAudioDevice(effects.device);
}

static void voice_lock_release(void)
{
    if (g_voice_lock) SDL_UnlockMutex(g_voice_lock);
    else if (effects.device) SDL_UnlockAudioDevice(effects.device);
}

static FILE *music_open_path(const char *path)
{
    /* Use the injected opener (main.c installs storage_open_loose).  No new
     * filesystem API is introduced here; an unset opener fails cleanly. */
    return g_music_open ? g_music_open(path) : NULL;
}

static int mix_volume(int32_t centibel)
{
    if (centibel >= 0) return SDL_MIX_MAXVOLUME;
    if (centibel <= -10000) return 0;
    return (int)lround(SDL_MIX_MAXVOLUME * pow(10.0, centibel / 2000.0));
}

static uint32_t le32(const Uint8 *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* The GOG score uses 44.1 kHz stereo PCM. Skip metadata including
 * RIFF word padding, and never feed trailing chunks to the mixer. */
static bool find_pcm(FILE *file, uint32_t *size)
{
    static const Uint8 pcm[] = {1,0, 2,0, 0x44,0xac,0,0, 0x10,0xb1,2,0, 4,0, 16,0};
    Uint8 h[16];
    if (fseek(file, 0, SEEK_END)) return false;
    long length = ftell(file);
    if (length < 12 || fseek(file, 0, SEEK_SET) || fread(h, 1, 12, file) != 12 ||
        memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return false;
    uint32_t left = le32(h + 4);
    if (left < 4 || left > (unsigned long)length - 8) return false;
    left -= 4;
    bool format = false;
    while (left >= 8 && fread(h, 1, 8, file) == 8) {
        left -= 8;
        uint32_t n = le32(h + 4);
        if (n > left || (n & 1u) > left - n) return false;
        if (!memcmp(h, "data", 4)) {
            *size = n;
            return format && n && n % 4 == 0;
        }
        if (!memcmp(h, "fmt ", 4) && n < sizeof pcm) return false;
        n += n & 1u;
        left -= n;
        if (!memcmp(h, "fmt ", 4)) {
            if (fread(h, 1, sizeof pcm, file) != sizeof pcm ||
                memcmp(h, pcm, sizeof pcm)) return false;
            format = true;
            n -= sizeof pcm;
        }
        if (fseek(file, (long)n, SEEK_CUR)) return false;
    }
    return false;
}

#if MUSIC_ASYNC
static void music_lock(void)
{
    if (bgm.lock) SDL_LockMutex(bgm.lock);
    else if (effects.device) SDL_LockAudioDevice(effects.device);
}

static void music_unlock(void)
{
    if (bgm.lock) SDL_UnlockMutex(bgm.lock);
    else if (effects.device) SDL_UnlockAudioDevice(effects.device);
}

/* Both need bgm.lock held. A semaphore, not a condition variable: SDL's
 * SDL_CondSignal() blocks until the woken thread has answered, and one caller
 * is the mixer callback. SDL_SemPost() never waits. */
static void music_wake_locked(void)
{
    if (!bgm.waiting) return;
    bgm.waiting = false;
    SDL_SemPost(bgm.wake);
}

static void music_wait_locked(void)
{
    bgm.waiting = true;
    SDL_UnlockMutex(bgm.lock);
    SDL_SemWait(bgm.wake);
    SDL_LockMutex(bgm.lock);
}

struct music_reader {
    FILE *file;
    bool loop;
    long start;
    uint32_t size, left;
    uint64_t generation;
    int16_t stage[MUSIC_STAGE_FRAMES][2];
};

static int music_reader_main(void *unused)
{
    (void)unused;
#ifdef __vita__
    /* 180 runs below the main thread (160) and mixer, but above the
     * filename voice loader (191) so shared card reads are not starved. */
    sceKernelChangeThreadPriority(sceKernelGetThreadId(), 180);
#endif
    struct music_reader r;
    memset(&r, 0, sizeof r);
    bool refilling = false;
    SDL_LockMutex(bgm.lock);
    for (;;) {
        /* A stop/play/close supersedes our file: only the reader closes it. */
        if (r.file && (r.generation != bgm.generation || bgm.quit)) {
            FILE *old = r.file;
            r.file = NULL;
            r.generation = 0;
            r.left = r.size = 0;
            refilling = false;
            SDL_UnlockMutex(bgm.lock);
            fclose(old);
            SDL_LockMutex(bgm.lock);
            continue;
        }
        if (bgm.quit) break;
        if (!r.file) {
            if (bgm.has_request && (bgm.pending_file || bgm.pending_path_set)) {
                FILE *f = bgm.pending_file;
                char path[sizeof bgm.pending_path];
                bool from_path = false;
                if (!f) {
                    memcpy(path, bgm.pending_path, sizeof path);
                    from_path = true;
                }
                bool loop = bgm.pending_loop;
                uint64_t gen = bgm.generation;
                bgm.pending_file = NULL;
                bgm.pending_path_set = false;
                bgm.has_request = false;
                SDL_UnlockMutex(bgm.lock);
                if (from_path) f = music_open_path(path);
                uint32_t size = 0;
                bool ok = f && find_pcm(f, &size);
                long start = ok ? ftell(f) : -1;
                if (ok && start < 0) ok = false;
                if (!ok) {
                    if (f) fclose(f);
                    SDL_LockMutex(bgm.lock);
                    if (gen == bgm.generation && !bgm.quit) {
                        bgm.head = bgm.count = bgm.phase = 0;
                        bgm.eof = false;
                        bgm.active = false;
                        music_error_store(1);
                    }
                    continue;
                }
                SDL_LockMutex(bgm.lock);
                if (gen != bgm.generation || bgm.quit) {
                    SDL_UnlockMutex(bgm.lock);
                    fclose(f);
                    SDL_LockMutex(bgm.lock);
                    continue;
                }
                r.file = f;
                r.loop = loop;
                r.start = start;
                r.size = r.left = size;
                r.generation = gen;
                refilling = false;
            } else {
                while (!bgm.quit && !bgm.has_request)
                    music_wait_locked();
                continue;
            }
        }
        if (r.left == 0) {
            if (!r.loop) {
                FILE *old = r.file;
                r.file = NULL;
                r.generation = 0;
                refilling = false;
                SDL_UnlockMutex(bgm.lock);
                fclose(old);
                SDL_LockMutex(bgm.lock);
                continue;
            }
            long start = r.start;
            FILE *f = r.file;
            uint64_t gen = r.generation;
            SDL_UnlockMutex(bgm.lock);
            int seek_rc = fseek(f, start, SEEK_SET);
            SDL_LockMutex(bgm.lock);
            if (gen != bgm.generation || bgm.quit) continue;
            if (seek_rc != 0) {
                bgm.head = bgm.count = bgm.phase = 0;
                bgm.eof = false;
                bgm.active = false;
                music_error_store(1);
                bgm.generation++;
                r.generation = 0;
                refilling = false;
                continue;
            }
            r.left = r.size;
        }
        unsigned free_frames = MUSIC_FRAMES - bgm.count;
        if (!refilling) {
            if (free_frames < MUSIC_REFILL_FRAMES) {
                music_wait_locked();
                continue;
            }
            refilling = true;
        }
        if (free_frames < MUSIC_STAGE_FRAMES) {
            /* Batch complete: sleep until the callback frees to the watermark. */
            refilling = false;
            continue;
        }
        unsigned n = r.left / 4;
        if (n > MUSIC_STAGE_FRAMES) n = MUSIC_STAGE_FRAMES;
        FILE *f = r.file;
        uint64_t gen = r.generation;
        SDL_UnlockMutex(bgm.lock);
        size_t got = fread(r.stage, 4, n, f);
        SDL_LockMutex(bgm.lock);
        if (gen != bgm.generation || r.generation != gen)
            continue; /* superseded during the read; discard staged samples */
        if (got != n) {
            bgm.head = bgm.count = bgm.phase = 0;
            bgm.eof = false;
            bgm.active = false;
            music_error_store(1);
            bgm.generation++;
            r.generation = 0;
            refilling = false;
            continue;
        }
        /* Generation check under the audio-state lock before publishing. */
        if (gen != bgm.generation || bgm.quit)
            continue;
        r.left -= n * 4;
        unsigned tail = (bgm.head + bgm.count) % MUSIC_FRAMES;
        unsigned first = MUSIC_FRAMES - tail;
        if (first > n) first = n;
        memcpy(bgm.samples[tail], r.stage, (size_t)first * 4);
        if (n > first)
            memcpy(bgm.samples[0], r.stage + first, (size_t)(n - first) * 4);
        bgm.count += n;
        bgm.primed = true;
        bgm.eof = (!r.left && !r.loop);
    }
    {
        FILE *old = r.file;
        r.file = NULL;
        SDL_UnlockMutex(bgm.lock);
        if (old) fclose(old);
    }
    return 0;
}

static void music_async_start(void)
{
    bgm.lock = SDL_CreateMutex();
    bgm.wake = SDL_CreateSemaphore(0);
    if (bgm.lock && bgm.wake)
        bgm.thread = SDL_CreateThreadWithStackSize(music_reader_main, "MusicReader",
                                                  128 * 1024, NULL);
    if (!bgm.thread) {
        if (bgm.wake) SDL_DestroySemaphore(bgm.wake);
        if (bgm.lock) SDL_DestroyMutex(bgm.lock);
        bgm.lock = NULL;
        bgm.wake = NULL;
    }
}

static void music_async_shutdown(void)
{
    if (!bgm.thread) return;
    FILE *pending;
    SDL_LockMutex(bgm.lock);
    bgm.quit = true;
    bgm.generation++;
    bgm.head = bgm.count = bgm.phase = 0;
    bgm.eof = false;
    bgm.active = false;
    music_error_store(0);
    pending = bgm.pending_file;
    bgm.pending_file = NULL;
    bgm.pending_path_set = false;
    bgm.has_request = false;
    music_wake_locked();
    SDL_UnlockMutex(bgm.lock);
    if (pending) fclose(pending);
    SDL_WaitThread(bgm.thread, NULL);
    bgm.thread = NULL;
}

static void music_async_release(void)
{
    int volume = music_volume_load(); /* Stock close leaves gain intact for a reopen. */
    if (bgm.wake) SDL_DestroySemaphore(bgm.wake);
    if (bgm.lock) SDL_DestroyMutex(bgm.lock);
    memset(&bgm, 0, sizeof bgm);
    music_volume_store(volume);
}

static void music_stock_stop(void)
{
    if (!effects.device) return;
    music_lock();
    bgm.head = bgm.count = bgm.phase = 0;
    bgm.eof = false;
    bgm.active = false;
    music_error_store(0);
    FILE *old = bgm.file;
    bgm.file = NULL;
    music_unlock();
    if (old) fclose(old);
}

static bool music_stock_play(FILE *file, bool loop)
{
    uint32_t size;
    if (!file) return false;
    if (!effects.device || !find_pcm(file, &size)) {
        fclose(file);
        return false;
    }
    long start = ftell(file);
    if (start < 0) {
        fclose(file);
        return false;
    }
    music_lock();
    FILE *old = bgm.file;
    bgm.start = start;
    bgm.file = file;
    bgm.left = bgm.size = size;
    bgm.loop = loop;
    bgm.head = bgm.count = bgm.phase = 0;
    bgm.eof = false;
    bgm.active = true;
    bgm.primed = false;
    music_error_store(0);
    music_unlock();
    if (old) fclose(old);
    return true;
}

static bool music_stock_pump(void)
{
    for (int i = 0; bgm.file && i < 12; ++i) {
        music_lock();
        unsigned tail = (bgm.head + bgm.count) % MUSIC_FRAMES;
        unsigned free_frames = MUSIC_FRAMES - bgm.count;
        music_unlock();
        if (!free_frames) break;
        unsigned n = MUSIC_FRAMES - tail;
        if (n > free_frames) n = free_frames;
        if (n > bgm.left / 4) n = bgm.left / 4;
        if (fread(bgm.samples + tail, 4, n, bgm.file) != n)
            goto fail;
        bgm.left -= n * 4;
        music_lock();
        bgm.count += n;
        bgm.eof = !bgm.left && !bgm.loop;
        bgm.active = (bgm.file != NULL) || bgm.eof || bgm.count > 0;
        bgm.primed = true;
        music_unlock();
        if (!bgm.left) {
            if (bgm.loop) {
                if (fseek(bgm.file, bgm.start, SEEK_SET)) goto fail;
                bgm.left = bgm.size;
            } else {
                fclose(bgm.file);
                bgm.file = NULL;
            }
        }
    }
    return true;
fail:
    music_stock_stop();
    return false;
}

void vita_music_stop(void)
{
    if (!effects.device) return;
    if (!bgm.thread) {
        music_stock_stop();
        return;
    }
    FILE *pending;
    SDL_LockMutex(bgm.lock);
    bgm.generation++;
    bgm.head = bgm.count = bgm.phase = 0;
    bgm.eof = false;
    bgm.active = false;
    music_error_store(0);
    pending = bgm.pending_file;
    bgm.pending_file = NULL;
    bgm.pending_path_set = false;
    bgm.has_request = false;
    music_wake_locked();
    SDL_UnlockMutex(bgm.lock);
    if (pending) fclose(pending);
}

bool vita_music_play(FILE *file, bool loop)
{
    if (!file) return false;
    if (!effects.device) {
        fclose(file);
        return false;
    }
    if (!bgm.thread)
        return music_stock_play(file, loop);
    FILE *discard;
    SDL_LockMutex(bgm.lock);
    bgm.generation++;
    bgm.head = bgm.count = bgm.phase = 0;
    bgm.eof = false;
    bgm.active = true;
    bgm.primed = false;
    music_error_store(0);
    discard = bgm.pending_file;
    bgm.pending_file = file;
    bgm.pending_path_set = false;
    bgm.pending_loop = loop;
    bgm.has_request = true;
    music_wake_locked();
    SDL_UnlockMutex(bgm.lock);
    if (discard) fclose(discard);
    return true;
}

bool vita_music_play_path(const char *path, bool loop)
{
    if (!path || !*path) return false;
    if (!effects.device) return false;
    if (!bgm.thread) {
        FILE *f = music_open_path(path);
        if (!f) return false;
        return music_stock_play(f, loop);
    }
    size_t len = strlen(path);
    if (len >= sizeof bgm.pending_path) return false;
    FILE *discard;
    SDL_LockMutex(bgm.lock);
    bgm.generation++;
    bgm.head = bgm.count = bgm.phase = 0;
    bgm.eof = false;
    bgm.active = true;
    bgm.primed = false;
    music_error_store(0);
    discard = bgm.pending_file;
    bgm.pending_file = NULL;
    memcpy(bgm.pending_path, path, len + 1u);
    bgm.pending_path_set = true;
    bgm.pending_loop = loop;
    bgm.has_request = true;
    music_wake_locked();
    SDL_UnlockMutex(bgm.lock);
    if (discard) fclose(discard);
    return true;
}

void vita_music_gain(int32_t centibel)
{
    if (!effects.device) return;
    music_volume_store(mix_volume(centibel));
}

bool vita_music_pump(void)
{
    if (!bgm.thread) return music_stock_pump();
    bool failed = __atomic_exchange_n(&bgm.error_pending, 0, __ATOMIC_ACQ_REL) != 0;
    return !failed;
}

uint64_t vita_music_underrun_frames(void)
{
    uint64_t frames = 0;
    if (bgm.lock) {
        SDL_LockMutex(bgm.lock);
        frames = bgm.underrun_frames;
        SDL_UnlockMutex(bgm.lock);
    } else if (effects.device) {
        SDL_LockAudioDevice(effects.device);
        frames = bgm.underrun_frames;
        SDL_UnlockAudioDevice(effects.device);
    }
    return frames;
}

uint32_t vita_music_buffered_frames(void)
{
    uint32_t frames = 0;
    if (bgm.lock) {
        SDL_LockMutex(bgm.lock);
        frames = bgm.count;
        SDL_UnlockMutex(bgm.lock);
    } else if (effects.device) {
        SDL_LockAudioDevice(effects.device);
        frames = bgm.count;
        SDL_UnlockAudioDevice(effects.device);
    }
    return frames;
}

#else
void vita_music_stop(void)
{
    if (!effects.device) return;
    SDL_LockAudioDevice(effects.device);
    bgm.head = bgm.count = bgm.phase = 0;
    bgm.eof = false;
    SDL_UnlockAudioDevice(effects.device);
    if (bgm.file) fclose(bgm.file);
    bgm.file = NULL;
}

bool vita_music_play(FILE *file, bool loop)
{
    uint32_t size;
    if (!file) return false;
    if (!effects.device || !find_pcm(file, &size)) {
        fclose(file);
        return false;
    }
    long start = ftell(file);
    if (start < 0) {
        fclose(file);
        return false;
    }
    vita_music_stop();
    bgm.start = start;
    bgm.file = file;
    bgm.left = bgm.size = size;
    bgm.loop = loop;
    return true;
}

bool vita_music_play_path(const char *path, bool loop)
{
    if (!path || !*path) return false;
    if (!effects.device) return false;
    FILE *f = music_open_path(path);
    if (!f) return false;
    return vita_music_play(f, loop);
}

void vita_music_gain(int32_t centibel)
{
    if (!effects.device) return;
    music_volume_store(mix_volume(centibel));
}

bool vita_music_pump(void)
{
    for (int i = 0; bgm.file && i < 12; ++i) {
        /* A consumer can only increase free space. Publish completed
         * frames under lock after the disk read has finished. */
        SDL_LockAudioDevice(effects.device);
        unsigned tail = (bgm.head + bgm.count) % MUSIC_FRAMES;
        unsigned free_frames = MUSIC_FRAMES - bgm.count;
        SDL_UnlockAudioDevice(effects.device);
        if (!free_frames) {
            break;
        }
        unsigned n = MUSIC_FRAMES - tail;
        if (n > free_frames) n = free_frames;
        if (n > bgm.left / 4) n = bgm.left / 4;
        if (fread(bgm.samples + tail, 4, n, bgm.file) != n) {
            goto fail;
        }
        bgm.left -= n * 4;
        SDL_LockAudioDevice(effects.device);
        bgm.count += n;
        bgm.eof = !bgm.left && !bgm.loop;
        SDL_UnlockAudioDevice(effects.device);
        if (!bgm.left) {
            if (bgm.loop) {
                if (fseek(bgm.file, bgm.start, SEEK_SET)) goto fail;
                bgm.left = bgm.size;
            } else {
                fclose(bgm.file);
                bgm.file = NULL;
            }
        }
    }
    return true;
fail:
    vita_music_stop();
    return false;
}

#endif

static Uint8 *read_clip_file(FILE *file, size_t *length)
{
    if (!file)
        return NULL;
    long size = -1;
    if (fseek(file, 0, SEEK_END) == 0)
        size = ftell(file);
    if (size <= 0 || size > PACK_LIMIT || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }

    Uint8 *data = malloc((size_t)size);
#if VOICE_LOADER
    /* Short reads let the main thread's music read in between. */
    size_t got = 0, n = 1;
    while (data && got < (size_t)size && n) {
        size_t want = (size_t)size - got;
        n = fread(data + got, 1, want < 32768 ? want : 32768, file);
        got += n;
    }
#else
    size_t got = data ? fread(data, 1, (size_t)size, file) : 0;
#endif
    fclose(file);
    if (got != (size_t)size) {
        free(data);
        return NULL;
    }
    *length = got;
    return data;
}

static void mix_effects(void *userdata, Uint8 *stream, int length)
{
    (void)userdata;
    memset(stream, 0, (size_t)length);
#if MUSIC_ASYNC
    uint64_t music_produced_frames = 0;
    if (bgm.lock) SDL_LockMutex(bgm.lock);
    unsigned music_free_before = MUSIC_FRAMES - bgm.count;
#endif
    const int bgm_mix_volume = music_volume_load();
    /* 44100 / 48000 = 147 / 160. Carry phase through reads and loops.
     * At a one-shot's last sample hold the endpoint until its duration
     * expires. A temporarily empty queue must not advance the clock. */
    for (int offset = 0; offset < length;) {
        int frames = 0;
        while (frames < 1024 && frames < (length - offset) / 4 &&
               (bgm.count >= 2 || (bgm.eof && bgm.count))) {
            unsigned next = bgm.count > 1 ? (bgm.head + 1) % MUSIC_FRAMES : bgm.head;
            int phase = (int)bgm.phase;
            for (int c = 0; c < 2; ++c)
                bgm.scratch[frames][c] = (int16_t)((bgm.samples[bgm.head][c] * (160 - phase)
                                                + bgm.samples[next][c] * phase) / 160);
            ++frames;
#if MUSIC_ASYNC
            ++music_produced_frames;
#endif
            bgm.phase += 147;
            if (bgm.phase >= 160) {
                bgm.phase -= 160;
                bgm.head = (bgm.head + 1) % MUSIC_FRAMES;
                --bgm.count;
            }
        }
        if (!frames) break;
        SDL_MixAudioFormat(stream + offset, (Uint8 *)bgm.scratch, AUDIO_S16SYS, frames * 4, bgm_mix_volume);
        offset += frames * 4;
    }
#if MUSIC_ASYNC
    if (bgm.active && !bgm.eof) {
        uint64_t want_frames = length > 0 ? (uint64_t)length / 4u : 0u;
        if (!bgm.primed) {
            bgm.start_frames += want_frames;
        } else if (music_produced_frames < want_frames) {
            bgm.underrun_events++;
            bgm.underrun_frames += want_frames - music_produced_frames;
        }
    }
    unsigned music_free_after = MUSIC_FRAMES - bgm.count;
    if (bgm.wake && music_free_before < MUSIC_REFILL_FRAMES &&
        music_free_after >= MUSIC_REFILL_FRAMES)
        music_wake_locked();
    if (bgm.lock) SDL_UnlockMutex(bgm.lock);
#endif
    if (g_voice_lock) SDL_LockMutex(g_voice_lock);
    for (unsigned slot = 0; slot <= AUDIO_SE_COUNT; ++slot) {
        struct voice *voice = &effects.voices[slot];
#if SE_MONO_CACHE
        Uint32 frames = voice_frames_remaining(voice);
        if (!frames)
            continue;
        Uint32 out_frames = (Uint32)length / 4u;
        if (frames > out_frames)
            frames = out_frames;
        if (!frames)
            continue;
        Uint32 frame_bytes = voice_frame_bytes(voice);
        Uint32 consumed = frames * frame_bytes;
        if (!voice->mono) {
            SDL_MixAudioFormat(stream, voice->data + voice->position, AUDIO_S16SYS, consumed, voice->volume);
        } else {
            enum { MONO_MIX_FRAMES = 512 };
            int16_t doubled[MONO_MIX_FRAMES][2];
            const int16_t *src = (const int16_t *)(voice->data + voice->position);
            Uint32 done = 0;
            Uint32 out_offset = 0;
            while (done < frames) {
                Uint32 n = frames - done;
                if (n > (Uint32)MONO_MIX_FRAMES)
                    n = (Uint32)MONO_MIX_FRAMES;
                for (Uint32 i = 0; i < n; ++i) {
                    int16_t sample = src[done + i];
                    doubled[i][0] = sample;
                    doubled[i][1] = sample;
                }
                SDL_MixAudioFormat(stream + out_offset, (Uint8 *)doubled, AUDIO_S16SYS, (int)(n * 4u), voice->volume);
                done += n;
                out_offset += n * 4u;
            }
        }
        voice->position += consumed;
#else
        Uint32 bytes = voice->bytes - voice->position;
        if (!bytes)
            continue;
        if (bytes > (Uint32)length)
            bytes = (Uint32)length;
        SDL_MixAudioFormat(stream, voice->data + voice->position, AUDIO_S16SYS, bytes, voice->volume);
        voice->position += bytes;
#endif
    }
    if (g_voice_lock) SDL_UnlockMutex(g_voice_lock);
}

static bool load_voice(const se_blob_t *blob, struct voice *voice)
{
    if (!blob->size || blob->size > INT_MAX)
        return false;

    SDL_RWops *source = SDL_RWFromConstMem(blob->data, (int)blob->size);
    if (!source)
        return false;

    SDL_AudioSpec wav;
    Uint8 *samples;
    Uint32 bytes;
    if (!SDL_LoadWAV_RW(source, 1, &wav, &samples, &bytes)) {
        return false;
    }

    SDL_AudioCVT converter;
    int setup = SDL_BuildAudioCVT(&converter, wav.format, wav.channels, wav.freq,
                                  AUDIO_S16SYS, MIX_CHANNELS, MIX_RATE);
    if (setup < 0 || !converter.len_mult || !bytes ||
        bytes > (unsigned)(INT_MAX / converter.len_mult)) {
        SDL_FreeWAV(samples);
        return false;
    }

    converter.len = (int)bytes;
    converter.buf = SDL_malloc((size_t)bytes * (size_t)converter.len_mult);
    if (!converter.buf) {
        SDL_FreeWAV(samples);
        return false;
    }
    memcpy(converter.buf, samples, bytes);
    SDL_FreeWAV(samples);

    if (SDL_ConvertAudio(&converter) < 0 || converter.len_cvt <= 0 || converter.len_cvt % 4) {
        SDL_free(converter.buf);
        return false;
    }
    voice->data = converter.buf;
    voice->bytes = (Uint32)converter.len_cvt;
    voice->position = voice->bytes;
#if SE_PREDECODE
    voice->capacity = (Uint32)((size_t)bytes * (size_t)converter.len_mult);
    /* The converter over-allocates; return the slack so more sounds fit. */
    Uint8 *fitted = SDL_realloc(converter.buf, (size_t)converter.len_cvt);
    if (fitted) {
        voice->data = fitted;
        voice->capacity = voice->bytes;
    }
#endif
#if SE_MONO_CACHE
    voice->mono = false;
#endif
    return true;
}

#if SE_MONO_CACHE
/* SE-A predecode with VITA_SE_MONO_CACHE: mono sources stay 48 kHz mono S16
 * (half the cache) and are doubled to stereo only while mixing.  Stereo
 * sources keep the original mono->stereo target.  The filename voice slot
 * (SE-B) continues to use load_voice() above and therefore stays stereo. */
static bool load_voice_se(const se_blob_t *blob, struct voice *voice)
{
    if (!blob->size || blob->size > INT_MAX)
        return false;

    SDL_RWops *source = SDL_RWFromConstMem(blob->data, (int)blob->size);
    if (!source)
        return false;

    SDL_AudioSpec wav;
    Uint8 *samples;
    Uint32 bytes;
    if (!SDL_LoadWAV_RW(source, 1, &wav, &samples, &bytes)) {
        return false;
    }

    bool mono = wav.channels == 1;
    int target_channels = mono ? 1 : MIX_CHANNELS;
    Uint32 frame_bytes = mono ? 2u : 4u;
    SDL_AudioCVT converter;
    int setup = SDL_BuildAudioCVT(&converter, wav.format, wav.channels, wav.freq,
                                  AUDIO_S16SYS, target_channels, MIX_RATE);
    if (setup < 0 || !converter.len_mult || !bytes ||
        bytes > (unsigned)(INT_MAX / converter.len_mult)) {
        SDL_FreeWAV(samples);
        return false;
    }

    converter.len = (int)bytes;
    converter.buf = SDL_malloc((size_t)bytes * (size_t)converter.len_mult);
    if (!converter.buf) {
        SDL_FreeWAV(samples);
        return false;
    }
    memcpy(converter.buf, samples, bytes);
    SDL_FreeWAV(samples);

    if (SDL_ConvertAudio(&converter) < 0 || converter.len_cvt <= 0 ||
        converter.len_cvt % (int)frame_bytes) {
        SDL_free(converter.buf);
        return false;
    }
    voice->data = converter.buf;
    voice->bytes = (Uint32)converter.len_cvt;
    voice->position = voice->bytes;
    voice->capacity = (Uint32)((size_t)bytes * (size_t)converter.len_mult);
    voice->mono = mono;
    /* The converter over-allocates; return the slack so more sounds fit. */
    Uint8 *fitted = SDL_realloc(converter.buf, (size_t)converter.len_cvt);
    if (fitted) {
        voice->data = fitted;
        voice->capacity = voice->bytes;
    }
    return true;
}
#endif

/* SE predecode: one background thread walks the 110 pack slots
 * (AUDIO_SE_COUNT), decodes blobs that are present, and publishes each
 * buffer only if the slot is still empty, under the audio lock, until the
 * speculative cache reaches 8 MiB. Requested slots are decoded directly by
 * vita_effects_play() and never wait for this queue. */
#if SE_PREDECODE
enum { PREDECODE_BUDGET = 8 * 1024 * 1024 };
static struct {
    SDL_Thread *thread;
    SDL_mutex *lock;
    bool quit;
} predecode;

#if SE_MONO_CACHE
/* Order the predecode pass from pack metadata alone: predict the cached
 * output size of each WAV header and decode the smallest first.  Shorter
 * effects finish first, so the largest number of slots is ready as early as
 * possible; ties keep slot order.  No gameplay frequency data is assumed. */
static uint32_t blob_estimated_cached_bytes(const se_blob_t *blob)
{
    const Uint8 *p = blob->data;
    Uint32 len = blob->size;
    if (!p || len < 12 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4))
        return blob->size;
    Uint32 pos = 12;
    Uint32 channels = 0, rate = 0, block_align = 0, data_size = 0;
    while (len - pos >= 8) {
        Uint32 n = le32(p + pos + 4);
        if (!memcmp(p + pos, "fmt ", 4)) {
            if (n < 16 || len - pos - 8 < 16)
                return blob->size;
            Uint16 format = (Uint16)(p[pos + 8] | (p[pos + 9] << 8));
            channels = (Uint32)(p[pos + 10] | (p[pos + 11] << 8));
            rate = le32(p + pos + 12);
            block_align = (Uint32)(p[pos + 20] | (p[pos + 21] << 8));
            if (format != 1 || !channels || !rate || !block_align)
                return blob->size;
        } else if (!memcmp(p + pos, "data", 4)) {
            if (n > len - pos - 8)
                return blob->size;
            data_size = n;
            break;
        }
        if (n > len - pos - 8)
            break;
        Uint32 step = n + (n & 1u);
        if (step > len - pos - 8)
            break;
        pos += 8 + step;
    }
    if (!channels || !rate || !block_align || !data_size)
        return blob->size;
    uint64_t frames =
        (uint64_t)(data_size / block_align) * (uint64_t)MIX_RATE / rate;
    uint64_t bytes = frames * (channels == 1 ? 2u : 4u);
    return bytes > UINT32_MAX ? UINT32_MAX : (Uint32)bytes;
}

static void se_predecode_build_order(unsigned order[AUDIO_SE_COUNT])
{
    Uint32 keys[AUDIO_SE_COUNT];
    for (unsigned i = 0; i < AUDIO_SE_COUNT; ++i) {
        order[i] = i;
        keys[i] = blob_estimated_cached_bytes(&effects.blobs[i]);
    }
    for (unsigned i = 1; i < AUDIO_SE_COUNT; ++i) {
        unsigned slot = order[i];
        Uint32 key = keys[i];
        unsigned j = i;
        while (j > 0 && keys[j - 1] > key) {
            order[j] = order[j - 1];
            keys[j] = keys[j - 1];
            --j;
        }
        order[j] = slot;
        keys[j] = key;
    }
}
#endif

static int se_predecode_main(void *unused)
{
    (void)unused;
#ifdef __vita__
    /* Below the main thread (160) and mixer, alongside the music reader. */
    sceKernelChangeThreadPriority(sceKernelGetThreadId(), 180);
#endif
#if SE_MONO_CACHE
    unsigned order[AUDIO_SE_COUNT];
    se_predecode_build_order(order);
    for (unsigned order_index = 0; order_index < AUDIO_SE_COUNT; ++order_index) {
        unsigned slot = order[order_index];
#else
    for (unsigned slot = 0; slot < AUDIO_SE_COUNT; ++slot) {
#endif
        SDL_LockMutex(predecode.lock);
        bool quit = predecode.quit;
        SDL_UnlockMutex(predecode.lock);
        if (quit) break;
        if (!effects.blobs[slot].size) continue;

        voice_lock_acquire();
        bool have = effects.voices[slot].data != NULL;
        size_t used = effects.decoded_bytes;
        voice_lock_release();
        if (have) continue;
#if SE_MONO_CACHE
        if (used >= PREDECODE_BUDGET) continue;
#else
        if (used >= PREDECODE_BUDGET) break;
#endif

        struct voice prepared = {0};
#if SE_MONO_CACHE
        if (!load_voice_se(&effects.blobs[slot], &prepared))
            continue;
#else
        if (!load_voice(&effects.blobs[slot], &prepared))
            continue;
#endif

        bool published = false, stop = false, over_budget = false;
        voice_lock_acquire();
        SDL_LockMutex(predecode.lock);
        stop = predecode.quit;
        SDL_UnlockMutex(predecode.lock);
        if (!stop && !effects.voices[slot].data) {
            if (effects.decoded_bytes + prepared.capacity <= (size_t)PREDECODE_BUDGET) {
                /* load_voice() leaves it finished, so the mixer skips it. */
                effects.voices[slot] = prepared;
                effects.decoded_bytes += prepared.capacity;
                published = true;
            } else {
                over_budget = true;
            }
        }
        voice_lock_release();
        if (!published) SDL_free(prepared.data);
#if SE_MONO_CACHE
        if (stop) break;
        if (over_budget) continue;
#else
        if (stop || over_budget) break;
#endif
    }
    return 0;
}

static void se_predecode_start(void)
{
    memset(&predecode, 0, sizeof predecode);
    predecode.lock = SDL_CreateMutex();
    if (predecode.lock)
        predecode.thread = SDL_CreateThreadWithStackSize(se_predecode_main, "SePredecode",
                                                         128 * 1024, NULL);
    if (!predecode.thread) {
        if (predecode.lock) SDL_DestroyMutex(predecode.lock);
        memset(&predecode, 0, sizeof predecode);
    }
}

static void se_predecode_stop(void)
{
    if (predecode.lock) {
        SDL_LockMutex(predecode.lock);
        predecode.quit = true;
        SDL_UnlockMutex(predecode.lock);
    }
    if (predecode.thread) {
        SDL_WaitThread(predecode.thread, NULL);
        predecode.thread = NULL;
    }
    if (predecode.lock) {
        SDL_DestroyMutex(predecode.lock);
        predecode.lock = NULL;
    }
    memset(&predecode, 0, sizeof predecode);
}
#endif

void vita_voice_set_opener(vita_voice_opener opener)
{
    effects.open_voice = opener;
}

void vita_music_set_opener(vita_music_opener opener)
{
    g_music_open = opener;
}

#if VOICE_LOADER
/* Reading and decoding a filename voice took 100-200 ms inside a simulation
 * tick. One low-priority thread does it instead. As in stock, a new request
 * stops the old voice at once and the new one starts when it is ready; only
 * the newest request may start. Lock order: loader.lock, then audio device.
 * loader.lock is never held during file access or decoding. */
static struct {
    SDL_Thread *thread;
    SDL_mutex *lock;
    SDL_cond *wake;
    vita_voice_opener open;
    char path[512];
    int volume;
    unsigned request;
    bool pending, quit;
} loader;

static int voice_loader_main(void *unused)
{
    (void)unused;
#ifdef __vita__
    /* 191 is the lowest user priority; the main thread runs at 160. */
    sceKernelChangeThreadPriority(sceKernelGetThreadId(), 191);
#endif
    SDL_LockMutex(loader.lock);
    for (;;) {
        while (!loader.pending && !loader.quit)
            SDL_CondWait(loader.wake, loader.lock);
        if (loader.quit) break;
        char path[sizeof loader.path];
        memcpy(path, loader.path, sizeof path);
        unsigned request = loader.request;
        int volume = loader.volume;
        vita_voice_opener open = loader.open;
        loader.pending = false;
        SDL_UnlockMutex(loader.lock);

        struct voice prepared = {0};
        size_t size;
        Uint8 *raw = read_clip_file(open(path), &size);
        if (raw) {
            se_blob_t blob = { .data = raw, .size = (uint32_t)size };
            if (!load_voice(&blob, &prepared)) prepared = (struct voice){0};
            free(raw);
        }
        prepared.position = 0;
        prepared.volume = volume;

        SDL_LockMutex(loader.lock);
        if (prepared.data && !loader.quit && request == loader.request) {
            /* voice_request() emptied the channel for this request. */
            voice_lock_acquire();
            effects.voices[AUDIO_SE_COUNT] = prepared;
            voice_lock_release();
        } else {
            SDL_free(prepared.data);
        }
    }
    SDL_UnlockMutex(loader.lock);
    return 0;
}

static void voice_loader_stop(void)
{
    if (loader.thread) {
        SDL_LockMutex(loader.lock);
        loader.quit = true;
        SDL_CondSignal(loader.wake);
        SDL_UnlockMutex(loader.lock);
        SDL_WaitThread(loader.thread, NULL);
    }
    if (loader.wake) SDL_DestroyCond(loader.wake);
    if (loader.lock) SDL_DestroyMutex(loader.lock);
    memset(&loader, 0, sizeof loader);
}

/* Without a thread every voice loads on the calling thread, as in stock. */
static void voice_loader_start(void)
{
    loader.lock = SDL_CreateMutex();
    loader.wake = SDL_CreateCond();
    if (loader.lock && loader.wake)
        loader.thread = SDL_CreateThreadWithStackSize(voice_loader_main, "VoiceLoader",
                                                      128 * 1024, NULL);
    if (!loader.thread) voice_loader_stop();
}

static bool voice_request(const char *path, int32_t centibel)
{
    size_t length = strlen(path);
    bool ok = length < sizeof loader.path;
    struct voice *channel = &effects.voices[AUDIO_SE_COUNT];
    SDL_LockMutex(loader.lock);
    voice_lock_acquire();
    Uint8 *previous = channel->data;
    *channel = (struct voice){0};
    voice_lock_release();
    ++loader.request;
    loader.pending = ok;
    if (ok) {
        memcpy(loader.path, path, length + 1);
        loader.volume = mix_volume(centibel);
        loader.open = effects.open_voice;
        SDL_CondSignal(loader.wake);
    }
    SDL_UnlockMutex(loader.lock);
    SDL_free(previous);
    return ok;
}
#endif

static bool voice_requested;   /* main thread only: a play since the last stop */

void vita_voice_stop(void)
{
    if (!voice_requested || !effects.device) return;
    voice_requested = false;
    struct voice *channel = &effects.voices[AUDIO_SE_COUNT];
#if VOICE_LOADER
    if (loader.thread) {
        SDL_LockMutex(loader.lock);
        ++loader.request;
        loader.pending = false;
        SDL_UnlockMutex(loader.lock);
    }
#endif
    voice_lock_acquire();
    Uint8 *previous = channel->data;
    *channel = (struct voice){0};
    voice_lock_release();
    SDL_free(previous);
}

bool vita_voice_play(const char *path, int32_t centibel)
{
    if (!effects.device || !effects.open_voice || !path || !*path) return false;
    voice_requested = true;
#if VOICE_LOADER
    if (loader.thread) return voice_request(path, centibel);
#endif

    /* DirectMusic unloads the previous filename segment before trying
     * the next one. Leave the cached SE-A slots and score untouched. */
    struct voice *channel = &effects.voices[AUDIO_SE_COUNT];
    voice_lock_acquire();
    Uint8 *previous = channel->data;
    *channel = (struct voice){0};
    voice_lock_release();
    if (previous) {
    }
    SDL_free(previous);

    size_t size;
    Uint8 *raw = read_clip_file(effects.open_voice(path), &size);
    if (!raw) return false;
    struct voice prepared = {0};
    se_blob_t blob = { .data = raw, .size = (uint32_t)size };
    bool ok = load_voice(&blob, &prepared);
    free(raw);
    if (!ok) return false;
    prepared.position = 0;
    prepared.volume = mix_volume(centibel);
    voice_lock_acquire();
    *channel = prepared;
    voice_lock_release();
    return true;
}

bool vita_effects_open(const char *pack_path)
{
    vita_effects_close();
#if SE_MONO_CACHE
    __atomic_store_n(&main_thread_conversions, 0, __ATOMIC_RELAXED);
#endif
    size_t pack_length;
    if (!pack_path || !*pack_path) return false;
    effects.pack = read_clip_file(fopen(pack_path, "rb"), &pack_length);
    if (!effects.pack || se_pack_parse(effects.pack, pack_length, AUDIO_SE_COUNT, effects.blobs, NULL)) {
        vita_effects_close();
        return false;
    }

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
        vita_effects_close();
        return false;
    }
    effects.initialized = true;
    SDL_AudioSpec spec = { .freq = MIX_RATE, .format = AUDIO_S16SYS,
                          .channels = MIX_CHANNELS, .samples = 1024, .callback = mix_effects };
    effects.device = SDL_OpenAudioDevice(NULL, 0, &spec, NULL, 0);
    if (!effects.device) {
        vita_effects_close();
        return false;
    }
    g_voice_lock = SDL_CreateMutex();
#if MUSIC_ASYNC
    music_async_start();
#endif
#if SE_PREDECODE
    se_predecode_start();
#endif
    SDL_PauseAudioDevice(effects.device, 0);
#if VOICE_LOADER
    voice_loader_start();
#endif
    return true;
}

#if SE_PREDECODE
bool vita_effects_play(int slot, int32_t centibel)
{
    if (!effects.device || slot < 0 || slot >= AUDIO_SE_COUNT || !effects.blobs[slot].size)
        return false;

    int volume = mix_volume(centibel);
    struct voice *voice = &effects.voices[slot];
    voice_lock_acquire();
    if (voice->data) {
        voice->position = 0;
        voice->volume = volume;
        voice_lock_release();
        return true;
    }
    voice_lock_release();

    /* Decode only this sound now; never wait for the predecode queue. */
    struct voice prepared = {0};
#if SE_MONO_CACHE
    __atomic_add_fetch(&main_thread_conversions, 1, __ATOMIC_RELAXED);
    bool decoded = load_voice_se(&effects.blobs[slot], &prepared);
#else
    bool decoded = load_voice(&effects.blobs[slot], &prepared);
#endif
    if (!decoded)
        return false;
    Uint8 *discard = NULL;
    voice_lock_acquire();
    if (!voice->data) {
        voice->data = prepared.data;
        voice->bytes = prepared.bytes;
        voice->capacity = prepared.capacity;
#if SE_MONO_CACHE
        voice->mono = prepared.mono;
#endif
        effects.decoded_bytes += prepared.capacity;
    } else {
        /* Predecode published this slot while we decoded: keep its buffer. */
        discard = prepared.data;
    }
    voice->position = 0;
    voice->volume = volume;
    voice_lock_release();
    SDL_free(discard);
    return true;
}
#else
bool vita_effects_play(int slot, int32_t centibel)
{
    if (!effects.device || slot < 0 || slot >= AUDIO_SE_COUNT || !effects.blobs[slot].size)
        return false;

    int volume = mix_volume(centibel);

    struct voice *voice = &effects.voices[slot];
    // The engine calls this function from its main thread. Decode outside the audio lock.
    struct voice prepared = {0};
    if (!voice->data) {
        if (!load_voice(&effects.blobs[slot], &prepared))
            return false;
    } else {
    }

    voice_lock_acquire();
    if (prepared.data)
        *voice = prepared;
    voice->position = 0;
    voice->volume = volume;
    voice_lock_release();
    return true;
}
#endif

void vita_effects_close(void)
{
#if VOICE_LOADER
    voice_loader_stop();
#endif
#if MUSIC_ASYNC
    music_async_shutdown();
#endif
#if SE_PREDECODE
    se_predecode_stop();
#endif
    vita_music_stop();
    if (effects.device)
        SDL_CloseAudioDevice(effects.device);
    if (g_voice_lock) {
        SDL_DestroyMutex(g_voice_lock);
        g_voice_lock = NULL;
    }
#if MUSIC_ASYNC
    music_async_release();
#endif
    for (unsigned slot = 0; slot <= AUDIO_SE_COUNT; ++slot)
        SDL_free(effects.voices[slot].data);
    free(effects.pack);
    if (effects.initialized)
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    memset(&effects, 0, sizeof effects);
}

#if SE_MONO_CACHE
uint64_t vita_effects_main_thread_conversions(void)
{
    return __atomic_load_n(&main_thread_conversions, __ATOMIC_RELAXED);
}
#endif
