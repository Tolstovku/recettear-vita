/*
 * sim_cost.h — cost profiler for the game step.
 *
 * Build with CMake -DVITA_SIM_COST=ON.  Link wrappers and a small stack timer partition every simulation tick
 * (from inside timing_adapter_frame when VITA_TIMING_ADAPTER is on, or
 * the main-loop sim block otherwise) into self-exclusive subsystem
 * buckets.  At most once per 120 loop frames (and early on a
 * scene/stage/map change) one JSON line with event="sim_cost" is written
 * through main.c's boot_event() into startup.jsonl.  No shared_profile
 * binary record is read or altered, and no printf happens per frame.
 *
 * Accounting contract: every bucket's "us" is exclusive self time
 * (elapsed minus nested child buckets); "inclusive_us" is its full wall
 * span.  With balanced scopes every tick satisfies
 *
 *     sum(buckets[].us) + unassigned_us == total_us
 *
 * where unassigned_us is tick wall time not inside any measured scope
 * (adapter dispatch/tick_step bookkeeping, wrapper overhead, gaps).
 * Per-frame work outside a tick (music pump / loading pump) is reported
 * separately under outside_tick and is NOT part of total_us.
 *
 * Without it all entry points below are macros expanding to ((void)0)
 * and evaluate no arguments; sim_cost.c/sim_cost_wrap.c are not built.
 */
#ifndef OPENRECET_VITA_SIM_COST_H
#define OPENRECET_VITA_SIM_COST_H

#include <stdint.h>

/* Bucket ids are always visible so call sites and host tests compile
 * unchanged when the profiler is compiled out (the macros discard them). */
enum sim_cost_bucket {
    SC_SIM = 0,          /* sim_step_a inclusive */
    SC_INGAME,           /* scene1_ingame_tick inclusive */
    SC_PARTICLES,        /* scene1_particles_tick */
    SC_RECORDS_B,        /* scene1_records_b_tick */
    SC_RECORDS_C,        /* table_c_tick */
    SC_AI,               /* actor_pass */
    SC_ANIM,             /* actor_bone_timers_tick */
    SC_COLLISION,        /* mapcol_ground / mapcol_ray */
    SC_PLAYER,           /* scene1_player_ctrl_tick / dungeon_player_tick */
    SC_PARTY,            /* party_tick */
    SC_ACTOR_SAY,        /* actor_say_tick */
    SC_EVENT,            /* dungeon_event_tick */
    SC_TUTORIAL,         /* scene1_tutorial_dispatch_tick */
    SC_DIALOGUE,         /* scene1_intro_dialogue_tick/fade_kick */
    SC_OBJECTS,          /* dobj_tick */
    SC_TRAPS,            /* trap_spots_tick */
    SC_DUNGEON,          /* dungeon_fall_tick */
    SC_HUD,              /* per-tick HUD animators */
    SC_AUDIO,            /* music_step_default + SE play calls */
    SC_INPUT,            /* input_vita_poll */
    SC_LOADING,          /* worker_load_run_deferred */
    SC_PARTICLES_OPEN,   /* particles_per_frame_open nested in particles */
    SC_PARTICLES_ACTIVE, /* active (type != -1) slot handling in particles loop */
    SC_RECORDS_B_ACTIVE, /* active (type != 0) slot body in records B loop */
    SC_COUNT
};

enum sim_cost_extra_bucket {
    SC_EXTRA_AUDIO_PUMP = 0,
    SC_EXTRA_LOADING_PUMP,
    SC_EXTRA_COUNT
};

/* Coarse room-render phases (outside the tick timeline, reported in the
 * same periodic sim_cost window under "room").  Marked once per phase
 * boundary in room.c's draw_room(), never per draw. */
enum sim_cost_room_phase {
    SC_ROOM_SETUP = 0,   /* records scan, camera, projections, walker prep */
    SC_ROOM_SKY,         /* map background + actor view plane */
    SC_ROOM_LIGHT,       /* stage_lighting + Hall cache frame flush */
    SC_ROOM_BATCH,       /* floor gather, phase2/table walkers, stage_add */
    SC_ROOM_PASS0,       /* stage pass 0 */
    SC_ROOM_OBJECTS0,    /* dungeon objects pass 0 */
    SC_ROOM_SHADOW,      /* character shadow render + depth finish */
    SC_ROOM_OBJECTS1,    /* dungeon objects pass 1 */
    SC_ROOM_ACTORS,      /* shop meshes, party, people, enemies */
    SC_ROOM_ALPHA,       /* wide followup + alpha prepass submit */
    SC_ROOM_PASS1,       /* stage pass 1 */
    SC_ROOM_PREPASS,     /* character prepass + translucent people */
    SC_ROOM_PASS2,       /* stage pass 2 */
    SC_ROOM_PASS3,       /* stage pass 3 */
    SC_ROOM_OBJECTS23,   /* dungeon objects pass 2/3 */
    SC_ROOM_POST,        /* chr walker + screen effects */
    SC_ROOM_RESTORE,     /* restore state + stats */
    SC_ROOM_COUNT
};

/* Aggregate static Hall opaque pass-0 breakdown (VITA_FAST_OPAQUE). */
typedef struct {
    uint32_t classified, gpu, cpu, reject_screen, reject_near;
    uint32_t bounds_hit, bounds_build, bounds_full;
    uint64_t vertices_gpu, vertices_cpu;
    uint64_t vertices_skipped_screen, vertices_skipped_near;
} sim_cost_opaque;

#ifdef VITA_OPAQUE_HSR
/* VITA_OPAQUE_HSR per-frame coverage (only accumulated when ON). */
typedef struct {
    uint32_t draws, stock_draws;
    uint64_t triangles, stock_triangles;
} sim_cost_opaque_hsr;
#endif

#ifdef VITA_SIM_COST

typedef void (*sim_cost_emit_fn)(const char *line);

void sim_cost_init(sim_cost_emit_fn emit);
void sim_cost_set_adapter_enabled(int enabled);
void sim_cost_frame_begin(uint32_t frame, int32_t scene, int32_t stage,
                          int32_t map_type);
void sim_cost_tick_begin(void);
void sim_cost_tick_end(void);
void sim_cost_note_adapter_sample(uint32_t frame_steps,
                                  uint32_t due_steps,
                                  uint32_t dropped_steps,
                                  uint32_t resync_events,
                                  uint32_t start_edges,
                                  uint32_t delayed_frames,
                                  uint32_t multi_step_frames,
                                  uint32_t paused_frames,
                                  uint64_t virtual_ms);
void sim_cost_enter(int bucket);
void sim_cost_leave(int bucket);
void sim_cost_extra_begin(int bucket);
void sim_cost_extra_end(int bucket);
void sim_cost_room_begin(void);
void sim_cost_room_phase(int phase);
void sim_cost_room_end(void);
void sim_cost_room_opaque(const sim_cost_opaque *counts);
#ifdef VITA_OPAQUE_HSR
void sim_cost_room_opaque_hsr(const sim_cost_opaque_hsr *counts);
#endif
void sim_cost_flush(void);
void sim_cost_shutdown(void);

#else /* !VITA_SIM_COST */

#define sim_cost_init(emit)                                             ((void)0)
#define sim_cost_set_adapter_enabled(enabled)                           ((void)0)
#define sim_cost_frame_begin(frame, scene, stage, map_type)             ((void)0)
#define sim_cost_tick_begin()                                           ((void)0)
#define sim_cost_tick_end()                                             ((void)0)
#define sim_cost_note_adapter_sample(a, b, c, d, e, f, g, h, i)         ((void)0)
#define sim_cost_enter(bucket)                                          ((void)0)
#define sim_cost_leave(bucket)                                          ((void)0)
#define sim_cost_extra_begin(bucket)                                    ((void)0)
#define sim_cost_extra_end(bucket)                                      ((void)0)
#define sim_cost_room_begin()                                           ((void)0)
#define sim_cost_room_phase(phase)                                      ((void)0)
#define sim_cost_room_end()                                             ((void)0)
#define sim_cost_room_opaque(counts)                                    ((void)0)
#ifdef VITA_OPAQUE_HSR
#define sim_cost_room_opaque_hsr(counts)                                ((void)0)
#endif
#define sim_cost_flush()                                                ((void)0)
#define sim_cost_shutdown()                                             ((void)0)

#endif /* VITA_SIM_COST */
#endif /* OPENRECET_VITA_SIM_COST_H */
