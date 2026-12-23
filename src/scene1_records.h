/*
 * scene1_records.h — scene-1 per-record table storage + maintenance.
 *
 * Chip C8g.1 (2026-05-23).  Ports the sim-side data plumbing the
 * scene-1 mesh walkers (C8c shop, C8d alpha, the unported narrow /
 * wide-followup) read from.  Two engine functions:
 *
 *   - FUN_0040f64b @ 0x40f64b (128 B) — sentinel-init preamble.
 *   - FUN_00459dfd L51-L81           — "highest non-sentinel index"
 *                                      counter scan over the same
 *                                      tables, called once at the top
 *                                      of scene1_render_meshes.
 *
 * The full FUN_0040f64b also touches sibling tables DAT_044e28fc (the
 * popup timers) / DAT_0695e07c / DAT_0064e818 and calls FUN_00414902;
 * all but DAT_0695e07c (no port mirror) are reset here too.
 *
 * Tables stay sentinel-empty until the sim-side populator FUN_0040fb3a
 * (8071 B, unported — "Mt. Everest" of the scene-1 render path) lands.
 * The counter-scan therefore lands 0/0/0 and every walker pass short-
 * circuits on its count gate, matching today's HOUSE dormancy.
 */
#ifndef SCENE1_RECORDS_H
#define SCENE1_RECORDS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Table sizes derive from the address-range deltas in FUN_00459dfd's
 * L51-L81 counter scan:
 *
 *   DAT_069b2fb0 .. DAT_06a46fb0  →  0x94000 bytes  →  4096 × 0x25 dw
 *   DAT_069324b0 .. DAT_06956cb0  →  0x24800 bytes  →   512 × 0x49 dw
 *   DAT_06956cd8 .. DAT_0695e078  →  0x073a0 bytes  →   200 × 0x25 dw
 */
#define SCENE1_RECORDS_A_COUNT   4096
#define SCENE1_RECORDS_A_STRIDE  0x25   /* dwords per entry */
#define SCENE1_RECORDS_B_COUNT   512
#define SCENE1_RECORDS_B_STRIDE  0x49
#define SCENE1_RECORDS_C_COUNT   200
#define SCENE1_RECORDS_C_STRIDE  0x25

/*
 * Record storage.  Engine globals:
 *   - DAT_069b2f80 → g_scene1_records_a slot 0 (stride 0x25 dw, 4096 slots)
 *   - DAT_069324b0 → g_scene1_records_b (stride 0x49 dw,  512 slots)
 *   - DAT_06956cd8 → g_scene1_records_c (stride 0x25 dw,  200 slots)
 *
 * Table A is anchored at DAT_069b2f80 (slot base = first field).  The
 * engine's Ghidra dump frequently uses DAT_069b2fb0 (= slot_base +
 * 0x30 = TYPE-field address) and DAT_069b2f8c (= slot_base + 0x0c =
 * vel.x address) as alternative names for the same storage — we anchor
 * at the slot base so all field offsets are non-negative.
 *
 * Sentinel conventions (from FUN_0040f64b):
 *   - A and C: TYPE-field == -1 means slot empty.
 *   - B:       [0] ==  0 means slot empty; [2] holds slot index.
 *
 * Table A slot layout — 0x25 dwords (148 B) per slot.  See FUN_0040fb3a +
 * FUN_00447f4f for the per-handler field meanings; the offsets here are
 * the universal ones read by every consumer.
 */
#define SCENE1_RECORDS_A_OFF_POS_X     0   /* DAT_069b2f80 */
#define SCENE1_RECORDS_A_OFF_POS_Y     1   /* DAT_069b2f84 */
#define SCENE1_RECORDS_A_OFF_POS_Z     2   /* DAT_069b2f88 */
#define SCENE1_RECORDS_A_OFF_VEL_X     3   /* DAT_069b2f8c */
#define SCENE1_RECORDS_A_OFF_VEL_Y     4   /* DAT_069b2f90 */
#define SCENE1_RECORDS_A_OFF_VEL_Z     5   /* DAT_069b2f94 */
#define SCENE1_RECORDS_A_OFF_ROT_X     6   /* DAT_069b2f98 */
#define SCENE1_RECORDS_A_OFF_ROT_Y     7   /* DAT_069b2f9c */
#define SCENE1_RECORDS_A_OFF_ROT_Z     8   /* DAT_069b2fa0 */
#define SCENE1_RECORDS_A_OFF_BASE_X    9   /* DAT_069b2fa4 */
#define SCENE1_RECORDS_A_OFF_BASE_Y   10   /* DAT_069b2fa8 */
#define SCENE1_RECORDS_A_OFF_BASE_Z   11   /* DAT_069b2fac */
#define SCENE1_RECORDS_A_OFF_TYPE     12   /* DAT_069b2fb0  (-1 = empty) */
#define SCENE1_RECORDS_A_OFF_AGE      13   /* DAT_069b2fb4  (tick counter) */
#define SCENE1_RECORDS_A_OFF_SCALE    14   /* DAT_069b2fb8  (spawn param_6, float) */
#define SCENE1_RECORDS_A_OFF_AUX_15   15   /* DAT_069b2fbc */
#define SCENE1_RECORDS_A_OFF_PARAM1   16   /* DAT_069b2fc0  (spawn param_7 / scratch) */
#define SCENE1_RECORDS_A_OFF_PARAM2   17   /* DAT_069b2fc4  (per-type scratch) */
#define SCENE1_RECORDS_A_OFF_AUX_18   18   /* DAT_069b2fc8 */

/*
 * Table B field offsets — populated as integrator + allocator handlers
 * reference them.  Field-0 is the slot-active flag AND the type field
 * (B sentinel: == 0 means empty; non-zero is the per-record type).
 * Field-2 (engine: DAT_069324b8) holds the slot's own index — set by the
 * sentinel-init in scene1_records_reset().
 *
 * Allocator-related offsets (touched by FUN_0044376a + FUN_00445a8c,
 * surveyed in docs/findings/scene1-table-b-allocators.md and ported in
 * C8j.5).  ACTIVE / TYPE alias: writing TYPE claims the slot and trips
 * the sentinel for subsequent allocator scans.
 */
#define SCENE1_RECORDS_B_OFF_ACTIVE     0    /* DAT_069324b0 (sentinel) */
#define SCENE1_RECORDS_B_OFF_TYPE       0    /* alias — type IS the sentinel */
#define SCENE1_RECORDS_B_OFF_FLAG_A     1    /* DAT_069324b4 (npc-alloc: flag; entity-alloc: 0) */
#define SCENE1_RECORDS_B_OFF_SELF_IDX   2    /* DAT_069324b8 */
#define SCENE1_RECORDS_B_OFF_FLAG_B     3    /* DAT_069324bc (entity-alloc: flag; npc-alloc: -1) */
#define SCENE1_RECORDS_B_OFF_OWNER_A    4    /* DAT_069324c0 (entity-alloc owner; npc-alloc: 0) */
#define SCENE1_RECORDS_B_OFF_OWNER_B    5    /* DAT_069324c4 (npc-alloc owner; entity-alloc: 0) */
#define SCENE1_RECORDS_B_OFF_AUX_9      9    /* DAT_069324d4 (per-type aux float; 0x2c bounce: ground threshold offset) */
#define SCENE1_RECORDS_B_OFF_POS_X      23   /* DAT_0693250c */
#define SCENE1_RECORDS_B_OFF_POS_Y      24   /* DAT_06932510 */
#define SCENE1_RECORDS_B_OFF_POS_Z      25   /* DAT_06932514 */
#define SCENE1_RECORDS_B_OFF_VEL_X      26   /* DAT_06932518 */
#define SCENE1_RECORDS_B_OFF_VEL_Y      27   /* DAT_0693251c */
#define SCENE1_RECORDS_B_OFF_VEL_Z      28   /* DAT_06932520 */
#define SCENE1_RECORDS_B_OFF_ALT_POS_X  29   /* DAT_06932524 (per-type alt-target / sub-pos) */
#define SCENE1_RECORDS_B_OFF_ALT_POS_Y  30   /* DAT_06932528 */
#define SCENE1_RECORDS_B_OFF_ALT_POS_Z  31   /* DAT_0693252c */
#define SCENE1_RECORDS_B_OFF_ROT_SCR    35   /* DAT_0693253c (rotation scratch) */
#define SCENE1_RECORDS_B_OFF_ROT_X      36   /* DAT_06932540 (a.k.a. NPC bend angle for many bodies) */
#define SCENE1_RECORDS_B_OFF_ROT_Z      37   /* DAT_06932544 (random rot.z, set by drift cluster tail) */
#define SCENE1_RECORDS_B_OFF_AGE        38   /* DAT_06932548 */
#define SCENE1_RECORDS_B_OFF_PART_IDX   39   /* DAT_0693254c (per-particle slot index in multi-spawn) */
#define SCENE1_RECORDS_B_OFF_AUX_SENT1  40   /* DAT_06932550 (= 0xffffffff in preamble) */
#define SCENE1_RECORDS_B_OFF_DRAG       42   /* DAT_06932558 (life timer / drag) */
#define SCENE1_RECORDS_B_OFF_AUX_B0     44   /* DAT_06932560 (per-type aux flag; e.g. 0x2f three-of-six split) */
#define SCENE1_RECORDS_B_OFF_SCALE_X    45   /* DAT_06932564 (= 1.0f in preamble) */
#define SCENE1_RECORDS_B_OFF_OWNER_FLAG 46   /* DAT_06932568 (entity-alloc: owner+0xeac; npc-alloc: 0) */
#define SCENE1_RECORDS_B_OFF_SCALE_Y    47   /* DAT_0693256c (entity-alloc only: 1.0f) */
#define SCENE1_RECORDS_B_OFF_BYTE_PAIR  48   /* DAT_06932570/71/72 — bytewise; preamble zeroes low 2 bytes only (entity-alloc only) */
#define SCENE1_RECORDS_B_OFF_AUX_C8     49   /* DAT_06932574 (= 0 in preamble) */
#define SCENE1_RECORDS_B_OFF_MATRIX0    50   /* DAT_06932578 — 16 floats follow */
#define SCENE1_RECORDS_B_OFF_LIFE_MULT  66   /* DAT_069325b8 (= 1.0f in preamble) */
#define SCENE1_RECORDS_B_OFF_AUX_C0     68   /* DAT_069325c0 (= 0 in preamble) */
#define SCENE1_RECORDS_B_OFF_AUX_SENT2  69   /* DAT_069325c4 (entity-alloc only: 0xffffffff) */
#define SCENE1_RECORDS_B_OFF_SEQ_ID     71   /* DAT_069325cc (post-incremented from g_scene1_record_b_seq_counter) */

/*
 * Table C layout differs from A: TYPE is at offset 10 dw (= 0x28
 * bytes), not 12 like table A.  The engine's "table C base" alias
 * DAT_06956cd8 IS that type-field address; the slot's true starting
 * field (pos.x) is 10 dw earlier at DAT_06956cb0.  See
 * docs/findings/scene1-record-populators.md for the full layout +
 * allocator FUN_0044aef0 reference.  Other C offsets are in
 * scene1_records_c_tick.h (consumer module).
 */
#define SCENE1_RECORDS_C_OFF_TYPE     10   /* DAT_06956cd8 (sentinel) */

extern int32_t g_scene1_records_a[SCENE1_RECORDS_A_COUNT * SCENE1_RECORDS_A_STRIDE];
extern int32_t g_scene1_records_b[SCENE1_RECORDS_B_COUNT * SCENE1_RECORDS_B_STRIDE];
extern int32_t g_scene1_records_c[SCENE1_RECORDS_C_COUNT * SCENE1_RECORDS_C_STRIDE];

/* VITA_TICKSUB_PARTICLE_IDLE_SKIP also turns on the active-slot mask below.
 * It visits the same slots in the same ascending order and falls back to the
 * plain walk when the table is nearly full.  -DPARTICLE_ACTIVE_MASK=0 leaves
 * it out. */
#if defined(VITA_TICKSUB_PARTICLE_IDLE_SKIP) && VITA_TICKSUB_PARTICLE_IDLE_SKIP && !defined(PARTICLE_ACTIVE_MASK)
#define PARTICLE_ACTIVE_MASK 1
#endif

#if defined(PARTICLE_ACTIVE_MASK) && PARTICLE_ACTIVE_MASK
/*
 * 4096-bit active-slot mask for table A.  The bit for slot i is set iff
 * slot i's TYPE was observed non-sentinel when the mask was last built or
 * last noted (spawn / test injection / type-148 restore).  The particle
 * tick walks only set bits in ascending slot order, preserving the stock
 * visit order and same-tick chained-spawn semantics; a stale set bit for a
 * slot killed outside the tick is harmless and is cleared when visited.
 * The mask starts invalid (BSS) so the first tick rebuilds it from the
 * real table contents.  Dense tables switch the iterator to the stock
 * ascending 0..4095 walk instead of bit-mask traversal.  The threshold is 768:
 * timing on a desktop computer put the break-even point at about 850
 * occupied slots.  All hot-path helpers are static inline.
 */
#define SCENE1_PARTICLES_ACTIVE_MASK_WORDS ((SCENE1_RECORDS_A_COUNT + 31) / 32)
#define SCENE1_PARTICLES_ACTIVE_MASK_DENSE_LIMIT 768
extern uint32_t scene1_particles_active_mask_bits[SCENE1_PARTICLES_ACTIVE_MASK_WORDS];
extern int32_t  scene1_particles_active_mask_tally;
extern int      scene1_particles_active_mask_ready;      /* 0 = dirty */
extern int      scene1_particles_active_mask_linear;     /* this tick */

void scene1_particles_active_mask_reset(void);
void scene1_particles_active_mask_invalidate(void);
void scene1_particles_active_mask_build_now(void);

static inline void scene1_particles_active_mask_note_activate(int slot)
{
    if (slot < 0 || slot >= SCENE1_RECORDS_A_COUNT) return;
    if (!scene1_particles_active_mask_ready) return;  /* rebuild will see it */
    const uint32_t bit = UINT32_C(1) << (slot & 31);
    if ((scene1_particles_active_mask_bits[slot >> 5] & bit) != 0) return;
    scene1_particles_active_mask_bits[slot >> 5] |= bit;
    scene1_particles_active_mask_tally++;
}

static inline void scene1_particles_active_mask_note_deactivate(int slot)
{
    if (slot < 0 || slot >= SCENE1_RECORDS_A_COUNT) return;
    if (!scene1_particles_active_mask_ready) return;
    const uint32_t bit = UINT32_C(1) << (slot & 31);
    if ((scene1_particles_active_mask_bits[slot >> 5] & bit) == 0) return;
    scene1_particles_active_mask_bits[slot >> 5] &= ~bit;
    if (scene1_particles_active_mask_tally > 0)
        scene1_particles_active_mask_tally--;
}

static inline __attribute__((always_inline)) int scene1_particles_active_mask_next(int slot)
{
    int start = slot + 1;
    if (start < 0) start = 0;
    if (start >= SCENE1_RECORDS_A_COUNT) return SCENE1_RECORDS_A_COUNT;
    if (scene1_particles_active_mask_linear) return start;
    int w = start >> 5;
    uint32_t bits = scene1_particles_active_mask_bits[w] &
                    (~UINT32_C(0) << (start & 31));
    for (;;) {
        if (bits != 0)
            return w * 32 + __builtin_ctz(bits);
        if (++w >= SCENE1_PARTICLES_ACTIVE_MASK_WORDS)
            return SCENE1_RECORDS_A_COUNT;
        bits = scene1_particles_active_mask_bits[w];
    }
}

static inline __attribute__((always_inline)) int scene1_particles_active_mask_first(void)
{
    if (!scene1_particles_active_mask_ready)
        scene1_particles_active_mask_build_now();
    if (scene1_particles_active_mask_tally <= 0) {
        scene1_particles_active_mask_linear = 0;
        return SCENE1_RECORDS_A_COUNT;
    }
    scene1_particles_active_mask_linear =
        (scene1_particles_active_mask_tally >
         SCENE1_PARTICLES_ACTIVE_MASK_DENSE_LIMIT);
    if (scene1_particles_active_mask_linear) return 0;
    return scene1_particles_active_mask_next(-1);
}

static inline int scene1_particles_active_mask_count(void)
{
    return scene1_particles_active_mask_ready
               ? scene1_particles_active_mask_tally : -1;
}

static inline int scene1_particles_active_mask_is_set(int slot)
{
    if (slot < 0 || slot >= SCENE1_RECORDS_A_COUNT) return 0;
    if (!scene1_particles_active_mask_ready) return 0;
    return (scene1_particles_active_mask_bits[slot >> 5] >> (slot & 31)) & 1u;
}
#endif

/*
 * Table-B active-slot mask for the 512-slot skeleton/record table.
 * Comes with VITA_TICKSUB_PARTICLE_IDLE_SKIP; -DRECORD_B_ACTIVE_MASK=0 leaves
 * it out.
 *
 * The bit for slot i is set iff slot i's sentinel TYPE (dw 0) is non-zero.
 * All writers of the sentinel update the mask (spawn preambles, the two
 * effect-claim helpers, trap_body_spawn, party_skill7_caillou, the tick
 * kill helper and scene1_records_reset), so set bits are always live and
 * clear bits are always free.  The tick and both spawn allocators visit
 * set/clear bits in ascending order, preserving exact visit and allocation
 * order.  If the mask is not ready (e.g. a host test writes the table
 * directly) readers fall back to the stock linear scan.
 */
#ifndef RECORD_B_ACTIVE_MASK
#if defined(VITA_TICKSUB_PARTICLE_IDLE_SKIP) && VITA_TICKSUB_PARTICLE_IDLE_SKIP
#define RECORD_B_ACTIVE_MASK 1
#else
#define RECORD_B_ACTIVE_MASK 0
#endif
#endif

#if RECORD_B_ACTIVE_MASK
#define RECORD_B_MASK_WORDS ((SCENE1_RECORDS_B_COUNT + 31) / 32)
extern uint32_t g_scene1_records_b_active_mask_bits[RECORD_B_MASK_WORDS];
extern int32_t  g_scene1_records_b_active_mask_tally;
extern int      g_scene1_records_b_active_mask_ready;

void scene1_records_b_mask_reset(void);
void scene1_records_b_mask_invalidate(void);
void scene1_records_b_mask_build_now(void);

static inline void scene1_records_b_mask_note_activate(int slot)
{
    if (slot < 0 || slot >= SCENE1_RECORDS_B_COUNT) return;
    if (!g_scene1_records_b_active_mask_ready) return;
    const uint32_t bit = UINT32_C(1) << (slot & 31);
    if ((g_scene1_records_b_active_mask_bits[slot >> 5] & bit) != 0) return;
    g_scene1_records_b_active_mask_bits[slot >> 5] |= bit;
    g_scene1_records_b_active_mask_tally++;
}

static inline void scene1_records_b_mask_note_deactivate(int slot)
{
    if (slot < 0 || slot >= SCENE1_RECORDS_B_COUNT) return;
    if (!g_scene1_records_b_active_mask_ready) return;
    const uint32_t bit = UINT32_C(1) << (slot & 31);
    if ((g_scene1_records_b_active_mask_bits[slot >> 5] & bit) == 0) return;
    g_scene1_records_b_active_mask_bits[slot >> 5] &= ~bit;
    if (g_scene1_records_b_active_mask_tally > 0)
        g_scene1_records_b_active_mask_tally--;
}

static inline int scene1_records_b_mask_next(int slot)
{
    int start = slot + 1;
    if (start < 0) start = 0;
    if (start >= SCENE1_RECORDS_B_COUNT) return SCENE1_RECORDS_B_COUNT;
    int w = start >> 5;
    uint32_t bits = g_scene1_records_b_active_mask_bits[w] &
                    (~UINT32_C(0) << (start & 31));
    for (;;) {
        if (bits != 0)
            return w * 32 + __builtin_ctz(bits);
        if (++w >= RECORD_B_MASK_WORDS) return SCENE1_RECORDS_B_COUNT;
        bits = g_scene1_records_b_active_mask_bits[w];
    }
}

static inline int scene1_records_b_mask_first(void)
{
    if (!g_scene1_records_b_active_mask_ready)
        scene1_records_b_mask_build_now();
    if (g_scene1_records_b_active_mask_tally <= 0)
        return SCENE1_RECORDS_B_COUNT;
    return scene1_records_b_mask_next(-1);
}

/* Lowest free slot >= start using the Table-B active mask, preserving the
 * stock ascending 0..511 allocation order.  Zero bits are candidates and
 * are verified against the live TYPE field (repairing a stale-zero bit).
 * Callers must check g_scene1_records_b_active_mask_ready and use the linear
 * fallback when the mask is dirty. */
static inline int scene1_records_b_mask_next_free(int start)
{
    if (start < 0) start = 0;
    if (start >= SCENE1_RECORDS_B_COUNT) return SCENE1_RECORDS_B_COUNT;
    int w = start >> 5;
    uint32_t free_bits = ~g_scene1_records_b_active_mask_bits[w] &
                         (~UINT32_C(0) << (start & 31));
    for (;;) {
        while (free_bits == 0) {
            if (++w >= RECORD_B_MASK_WORDS) return SCENE1_RECORDS_B_COUNT;
            free_bits = ~g_scene1_records_b_active_mask_bits[w];
        }
        const int idx = w * 32 + __builtin_ctz(free_bits);
        if (idx >= SCENE1_RECORDS_B_COUNT) return SCENE1_RECORDS_B_COUNT;
        if (g_scene1_records_b[idx * SCENE1_RECORDS_B_STRIDE] == 0)
            return idx;
        g_scene1_records_b_active_mask_bits[w] |= UINT32_C(1) << (idx & 31);
        g_scene1_records_b_active_mask_tally++;
        free_bits &= free_bits - 1u;
    }
}
#endif /* RECORD_B_ACTIVE_MASK */

/*
 * Per-pass active counts.  Engine globals:
 *   - DAT_0076b960 → g_scene1_records_a_count (Pass D bound)
 *   - DAT_0076b964 → g_scene1_records_b_count (Pass B+C bound, wide
 *                                              walker; narrow walker
 *                                              shares)
 *   - DAT_0076b968 → g_scene1_records_c_count (alpha-walker bound)
 *
 * Each is set to "one past the last non-sentinel slot" by
 * scene1_records_counter_scan() — NOT a count of active records.
 */
extern int g_scene1_records_a_count;
extern int g_scene1_records_b_count;
extern int g_scene1_records_c_count;

/*
 * Sentinel-reset the three record tables.  Engine FUN_0040f64b @ 0x40f64b
 * (3-table preamble only — sibling tables deferred).  Call sites in the
 * engine pass param_1=1 except for two dispatch sites Ghidra failed to
 * argpush; for scene-1 entry, pass reset_c=1 to match the typical case.
 */
void scene1_records_reset(int reset_c);

/*
 * Recompute the three per-pass active counts from the table contents.
 * Engine FUN_00459dfd L51-L81.  Called once at the top of
 * scene1_render_meshes (FUN_00459dfd in the engine).
 */
void scene1_records_counter_scan(void);

/*
 * MVP test helper.  Manually populate table-A slot 0 with a single
 * type-0x92 (color-cycle billboard) record at the given world position,
 * then bump g_scene1_records_a_count to 1 so the renderers' count gate
 * passes.  Used by --show-pass-f-test in main.c to validate the
 * scene1_pass_f render path without needing the integrator or spawn API
 * ported yet.
 *
 * Writes through SCENE1_RECORDS_A_OFF_* with the field semantics
 * FUN_004161c7's Pass F (L423-481) expects.
 */
void scene1_records_inject_test_type92(float pos_x, float pos_y,
                                       float pos_z);

#ifdef __cplusplus
}
#endif

#endif /* SCENE1_RECORDS_H */
