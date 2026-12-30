#include <time.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include <psp2/display.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/stat.h>
#include <psp2/io/fcntl.h>
#include <vita2d.h>
#if defined(VITA_MEM_TRACE) && VITA_MEM_TRACE
#include <psp2/kernel/sysmem.h>
#include "vita/mem_trace.h"
#endif

#ifdef VITA_TEST_REPLAY
#include "party_pass.h"
#endif
#include "audio.h"
#include "audio_fade.h"
#include "effects.h"
#include "music.h"
#include "input.h"
#include "prewindow.h"
#include "render_quad.h"
#include "quad.h"
#include "rng.h"
#include "scene.h"
#include "scene_title.h"
#include "sim.h"
#include "tables.h"
#include "chr_sprite_meta.h"
#include "mesh_load.h"
#include "scene_map_meshes.h"
#include "scene1_walker_pass_init.h"
#include "scene1_particles_tick.h"
#include "room.h"
#include "scene1_hud.h"
#include "scene1_sim.h"
#include "scene1_fx_overlays.h"
#include "backdrop.h"
#include "customer_hearts.h"
#include "gxm_guard.h"
#include "depth.h"
#include "attract.h"
#include "scene1_dungeon_clear_banner.h"
#include "dungeon_results.h"
#include "scene_gameover.h"
#include "nowloading.h"
#include "scene1_shop_display.h"
#include "scene_guild.h"
#include "scene_buy.h"
#include "scene_pause.h"
#include "scene_day_end.h"
#include "scene_town_event.h"
#include "fade.h"
#include "scene_adv_guild.h"
#include "customer_service.h"
#include "choice_box.h"
#include "scene1_merchant_hud.h"
#include "scene1_display_menu.h"
#include "map_collision.h"
#include "scene_worldmap.h"
#include "scene1_player_ctrl.h"
#include "title_save_dialog.h"
#include "input_trace.h"
#include "scene1_top_hud.h"
#include "scene_table.h"
#include "scene_floor.h"
#include "scene_walls.h"
#include "scene_jutan.h"
#include "scene1_intro_dialogue.h"
#include "scene1_dialogue_run.h"
#include "scene1_dialogue_draw.h"
#include "scene1_camera.h"
#include "scene1_postload.h"
#include "save_work.h"
#include "stage_state.h"
#include "floor_layout.h"
#include "stage_gate.h"
#include "scene1_combat_sm.h"
#include "actor_table.h"
#include "model_render.h"
#include "scene_ingame.h"
#include "model_anchor.h"
#include "tables_enemy.h"
#include "dungeon_hud.h"
#include "scene1_preload.h"
#include "stage_palette.h"
#include "record_hit.h"
#include "sysassets.h"
#include "scene1_overlay_table.h"
#include "scene1_per_frame_open.h"
#include "scene1_effects.h"
#include "worker_load.h"
#include "save_bank.h"
#include "settings.h"
#include "save_io.h"
#include "input_vita.h"
#include "esc_dispatch.h"
#include "recet_ini.h"
#include "sha256.h"
#include "font.h"
#include "font_alloc.h"
#include "font_atlas.h"
#include "font_upload.h"
#include "scene1_fps.h"
#include "sprite_asset.h"
#include "storage.h"
#include "vita_sprite.h"
#include "shared_profile.h"
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
#include "vita/portrait_fast.h"
#endif
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
#include "font_draw.h"
#include "perf_mem.h"
#include "retail_image.h"
#endif
#if defined(VITA_PAUSE_PHYCONT) && VITA_PAUSE_PHYCONT
#include "vita/pause_phycont.h"
#endif
#include "level_abilities.h"
#ifdef VITA_ASYNC_LOG
#include "async_log.h"
#endif
#include "frame_sync.h"
#include "late_present.h"
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
#include "frame_pipeline.h"
#endif
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
#include "vita/gpu_late_cut.h"
#endif
#ifdef VITA_SIM_COST
#include "sim_cost.h"
#endif
#if defined(VITA_SCENE_CACHE) && VITA_SCENE_CACHE
#include "scene_cache.h"
#endif
#if defined(VITA_TIMING_ADAPTER) && VITA_TIMING_ADAPTER
#include "timing_adapter.h"
#endif
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
#include "wide_world.h"
#endif
#if defined(VITA_WIDE_CORNER_HUD) && VITA_WIDE_CORNER_HUD
#include "wide_corner_hud.h"
#include "party.h"
#include "dungeon_flow.h"
#include "news_daily.h"
#include "scene1_tutorial_dispatch.h"
#include "stage_load_pulse.h"
#endif
#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH
#include "vita/dungeon_bench.h"
#endif
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
#include "font_draw.h"
#endif
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
#include "vita/vert_jobs.h"
#endif

#define DATA_ROOT "ux0:data/VSBT00001"
#define ASSETS DATA_ROOT "/assets"

#if LATE_PRESENT_ENABLED
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
/* Test builds only: average time (0.01 ms) of each part of a picture over the
 * last 60 pictures: sim, draw, prepare, end, wait, retire, swap, tail, vblank. */
static uint32_t g_perf_acc[9], g_perf_show[9];
static uint64_t g_perf_last;
void perf_text_mark(int phase)
{
    const uint64_t now = (uint64_t)sceKernelGetProcessTimeWide();
    if (g_perf_last && (unsigned)phase < 9u) g_perf_acc[phase] += (uint32_t)(now - g_perf_last);
    g_perf_last = now;
}
extern void perf_text_reuse(unsigned out[4]);
/* Finer parts of one picture: time since the previous mark goes to part k. */
static uint32_t g_perf_part[16], g_perf_part_show[16];
void perf_part(int k)
{
    static uint64_t last;
    const uint64_t now = (uint64_t)sceKernelGetProcessTimeWide();
    if ((unsigned)k < 16u) g_perf_part[k] += (uint32_t)(now - last);
    last = now;
}
#ifdef VITA_FPS_PROFILE
/* every room draw of one picture in 600: instance, pass, slot, draws, mesh points, us */
static unsigned g_perf_pictures;
static void boot_event(const char *fmt, ...);
extern int prep_overlap_gxm_recording(void);
void perf_trace_draw(int i, int pass, int slot, int n, int verts, unsigned us)
{
    if (g_perf_pictures % 600u != 599u) return;
    boot_event("{\"event\":\"perf_draw\",\"i\":%d,\"pass\":%d,\"slot\":%d,\"n\":%d,\"verts\":%d,\"us\":%u,\"rec\":%d,\"tex\":\"%s\"}",
               i, pass, slot, n, verts, us, prep_overlap_gxm_recording(),
               (unsigned)slot < MESH_TEX_CACHE_CAP ? g_mesh_tex_cache.entries[slot].name : "");
}
#endif
static void perf_text_draw(IDirect3DDevice8 *dev)
{
#ifdef VITA_FPS_PROFILE
    g_perf_pictures++;
#endif
    static int n;
    if (++n >= 60) {
        n = 0;
        for (int i = 0; i < 9; ++i) { g_perf_show[i] = g_perf_acc[i] / 600u; g_perf_acc[i] = 0; }
        for (int i = 0; i < 16; ++i) { g_perf_part_show[i] = g_perf_part[i] / 600u; g_perf_part[i] = 0; }
    }
    const uint32_t *v = g_perf_show;
    char t[160];
    snprintf(t, sizeof t, "sim %u prep %u draw %u end %u wait %u ret %u swap %u tail %u vb %u",
             (unsigned)v[0], (unsigned)v[2], (unsigned)v[1], (unsigned)v[3], (unsigned)v[4],
             (unsigned)v[5], (unsigned)v[6], (unsigned)v[7], (unsigned)v[8]);
    render_quad_state_setup(dev);
    (void)font_draw_text(dev, 24.0f, 4.0f, t, 0xffffffffu, 0.7f);
    unsigned ru[4];
    perf_text_reuse(ru);
    (void)ru;
    const uint32_t *q = g_perf_part_show;
    snprintf(t, sizeof t, "pre %u rep %u shad %u item %u pers %u foll %u p1 %u p23 %u eff %u hud %u part %u dial %u over %u fade %u",
             (unsigned)q[0], (unsigned)q[1], (unsigned)q[2], (unsigned)q[3], (unsigned)q[4], (unsigned)q[5], (unsigned)q[6],
             (unsigned)q[7], (unsigned)q[8], (unsigned)q[9], (unsigned)q[10], (unsigned)q[11], (unsigned)q[12], (unsigned)q[13]);
    (void)font_draw_text(dev, 24.0f, 16.0f, t, 0xffffffffu, 0.7f);
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
    /* place of each portrait's own pixels, then of the drawn ones: C = CDRAM, M = main */
    if (portrait_fast_text(t, sizeof t)) {
        static char last[sizeof t];
        (void)font_draw_text(dev, 24.0f, 28.0f, t, 0xffffffffu, 0.7f);
        if (strcmp(t, last)) {
            memcpy(last, t, sizeof t);
            boot_event("{\"event\":\"portrait\",\"text\":\"%s\"}", t);
        }
    }
#endif
    vita_quad_batch_flush();
}
#endif
/* Completion callbacks keep the existing shared_profile phase markers around
 * the finish -> retire sequence; in split-swap mode the swap marker is
 * recorded at frame end when presentation is enqueued.  Hazard fences during
 * the simulation window use the raw wait (no phase marker writes inside sim). */
static void late_pair_wait(void)
{
    vita2d_wait_rendering_done();
    shared_profile_mark(SHARED_PROFILE_WAIT);
}

static void late_pair_retire(void)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    if (frame_pipeline_is_active()) {
        /* Pipeline retire callback runs after older-frame completion marks,
         * not necessarily after a full wait: flush only completed atlas
         * cells and queue textures with frame tags; no GPU wait. */
        font_slot_flush_retired();
        return;
    }
#endif
    /* late_pair_wait() (or a hazard fence) has already completed the GPU for
     * this frame; flush without issuing a redundant second GXM finish. */
    font_slot_flush_retired_completed();
    shared_profile_mark(SHARED_PROFILE_RETIRE);
}

static void late_pair_swap(void)
{
    vita2d_swap_buffers();
    shared_profile_mark(SHARED_PROFILE_SWAP);
}
#endif

#ifdef VITA_ASYNC_LOG
static void boot_event(const char *format, ...)
{
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
    if (dungeon_bench_tour_quiet()) return;
#endif
    va_list args;
    va_start(args, format);
    async_log_vprintf(format, args);
    va_end(args);
}

/* Durable events: stay synchronous because they record startup, failures,
 * GPU/GXM errors, risky stage/pipeline steps or shutdown. */
static void boot_event_durable(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    async_log_vprintf_sync(format, args);
    va_end(args);
}
#else
static void boot_event(const char *format, ...)
{
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
    if (dungeon_bench_tour_quiet()) return;
#endif
    FILE *report = fopen(DATA_ROOT "/startup.jsonl", "a");
    if (!report)
        return;
    va_list args;
    va_start(args, format);
    vfprintf(report, format, args);
    va_end(args);
    fputc('\n', report);
    fclose(report);
}
#define boot_event_durable boot_event
#endif
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
/* Free memory in KiB.  Pictures released just before are still counted as used:
 * they go back a few pictures later (see the next "scene" line). */
void perf_mem_event(const char *at)
{
    SceKernelFreeMemorySizeInfo mem;
    memset(&mem, 0, sizeof mem);
    mem.size = (int)sizeof mem;
    if (sceKernelGetFreeMemorySize(&mem) < 0) return;
    int pause = 0;
#if defined(VITA_PAUSE_PHYCONT) && VITA_PAUSE_PHYCONT
    pause = pause_phycont_made();
#endif
    boot_event("{\"event\":\"mem\",\"at\":\"%s\",\"scene\":%d,\"map\":%d,\"stage\":%d,"
               "\"cdram_k\":%d,\"user_k\":%d,\"phycont_k\":%d,\"pause_phycont\":%d}",
               at, (int)g_scene_state, (int)mapcol_maptype(), (int)g_stage_b4dc,
               mem.size_cdram >> 10, mem.size_user >> 10, mem.size_phycont >> 10, pause);
}
#endif
#if defined(VITA_MEM_TRACE) && VITA_MEM_TRACE
/* Production memory callbacks: the query is the same
 * sceKernelGetFreeMemorySize used by the existing pause_early event; event
 * lines go through boot_event only when the module decides to sample an
 * event, never once per frame. */
static int mem_trace_vita_read(mem_trace_mem *out, void *user)
{
    (void)user;
    SceKernelFreeMemorySizeInfo mem;
    memset(&mem, 0, sizeof mem);
    mem.size = (int)sizeof mem;
    if (sceKernelGetFreeMemorySize(&mem) < 0) return 0;
    out->free_user = (uint32_t)mem.size_user;
    out->free_cdram = (uint32_t)mem.size_cdram;
    out->total_user = 0;
    out->total_cdram = 0;
    return 1;
}
static void mem_trace_vita_emit(const char *line, int durable, void *user)
{
    (void)user;
    if (durable) boot_event_durable("%s", line);
    else boot_event("%s", line);
}
static void mem_trace_vita_init(void)
{
    const mem_trace_ops ops = { mem_trace_vita_read, mem_trace_vita_emit, NULL };
    mem_trace_prod_init(&ops);
}
#endif

#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH
static void dungeon_bench_boot_log(const char *line)
{
    boot_event_durable("%s", line);
}
#endif

#ifdef VITA_SIM_COST
/* Profiler output reuses the existing startup.jsonl boot_event writer;
 * called only at window flush (every 120 loop frames / scene-stage change). */
static void sim_cost_emit_boot(const char *line)
{
    boot_event("%s", line);
}
#endif

#ifdef VITA_FPS_PROFILE
#include <string.h>
#include "fps_profile.h"
#define FPS_PROFILE_WINDOW 120
fps_profile g_fps_profile;
uint64_t fps_profile_now(void) { return sceKernelGetProcessTimeWide(); }

/* One line per window. Reports the cost of a timer read so the probe's own
 * overhead (timer_reads x read cost) can be subtracted or bounded. */
static void fps_profile_flush(unsigned frame)
{
    const fps_profile *p = &g_fps_profile;
    uint64_t t0 = fps_profile_now();
    volatile uint64_t sink = 0;
    for (int i = 0; i < 256; i++) sink += fps_profile_now();
    uint64_t read_ns = (fps_profile_now() - t0) * 1000u / 257u;
    (void)sink;
    char line[1024];
    int n = snprintf(line, sizeof line,
        "{\"event\":\"fps_profile\",\"frame\":%u,\"frames\":%u,\"timer_read_ns\":%llu,\"timer_reads\":%u,"
        "\"dungeon_frames\":%u,\"reuse_slot\":%d,"
        "\"vertices\":%u,\"indices\":%u,\"bytes\":%llu,\"copy_bytes\":%llu,\"clipped_triangles\":%u,\"calls\":[",
        frame, p->frames, (unsigned long long)read_ns, p->timer_reads, p->dungeon_frames, (int)p->reuse_slot,
        p->vertices, p->indices, (unsigned long long)p->bytes, (unsigned long long)p->copy_bytes, p->clipped_triangles);
    for (int i = 0; i < FPS_T_COUNT && n < (int)sizeof line; i++)
        n += snprintf(line + n, sizeof line - n, "%s%u", i ? "," : "", p->calls[i]);
    if (n < (int)sizeof line) n += snprintf(line + n, sizeof line - n, "],\"usec\":[");
    for (int i = 0; i < FPS_T_COUNT && n < (int)sizeof line; i++)
        n += snprintf(line + n, sizeof line - n, "%s%llu", i ? "," : "", (unsigned long long)p->usec[i]);
    if (n < (int)sizeof line) n += snprintf(line + n, sizeof line - n, "],\"reasons\":[");
    for (int i = 0; i < FPS_R_COUNT && n < (int)sizeof line; i++)
        n += snprintf(line + n, sizeof line - n, "%s%u", i ? "," : "", p->reasons[i]);
    if (n < (int)sizeof line) snprintf(line + n, sizeof line - n, "]}");
    boot_event("%s", line);
    memset(&g_fps_profile, 0, sizeof g_fps_profile);
    g_fps_profile.reuse_slot = -1;   /* until a room frame reports it */
}
#endif

static int fail_startup(const char *stage)
{
    boot_event_durable("{\"event\":\"failed\",\"stage\":\"%s\"}", stage);
    fprintf(stderr, "Recettear-Vita startup failed at %s\n", stage);
#if defined(VITA_MEM_TRACE) && VITA_MEM_TRACE
    mem_trace_prod_shutdown();
#endif
#ifdef VITA_ASYNC_LOG
    /* Early return paths return fail_startup(...) directly, bypassing
     * cleanup: drain and join the writer before the process goes away. */
    async_log_shutdown();
#endif
    return 1;
}

static void report_texture(const sprite_t *sprite)
{
    vita2d_texture *texture = sprite->tex;
    uint8_t digest[SHA256_DIGEST_LEN];
    sha256_ctx hash;
    sha256_init(&hash);
    const uint8_t *pixels = vita2d_texture_get_datap(texture);
    size_t pitch = vita2d_texture_get_stride(texture);
    for (uint32_t row = 0; row < sprite->height; ++row)
        sha256_update(&hash, pixels + row * pitch, (size_t)sprite->width * 4);
    sha256_final(&hash, digest);
    char hex[65];
    for (size_t byte = 0; byte < sizeof digest; ++byte)
        snprintf(hex + byte * 2, 3, "%02x", (unsigned)digest[byte]);
    boot_event("{\"event\":\"texture\",\"width\":%u,\"height\":%u,\"bgra_sha256\":\"%s\"}",
               sprite->width, sprite->height, hex);
}

unsigned int _newlib_heap_size_user = 96 * 1024 * 1024;
static IDirect3DDevice8 video_device;

static int street_disabled;

/* Release dungeon-owned resources at the stage boundary, after the last
 * rendered frame. Actor sheets are shared with the shop and story events. */
static int g_stage_resources_loaded;
static int32_t g_stage_resources_index = -1;

static void unload_dungeon(void)
{
    g_stage_resources_loaded = 0;
    g_stage_resources_index = -1;
    model_render_unload();
    scene1_walker_dobj_unload();
    scene_map_meshes_unload_dobj();
    dungeon_hud_unload();
    scene1_dungeon_clear_banner_unload();
    scene1_effects_unload_dungeon();
}

static void load_stage_common(int allow_same_stage_reuse)
{
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    /* Old floor textures are retired before the new set is loaded.  Drain
     * the deferred frame and retire old resources at this closed boundary
     * so old and new texture sets are never resident together. */
    frame_pipeline_floor_load_begin();
#endif
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
    portrait_fast_forget();
#endif
#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH
    /* Seed the RNG immediately before the stage load consumes any
     * (floor layout, actor_spawn_reset, enemy placement).  No-op unless the
     * bench is loading its current target. */
    dungeon_bench_before_stage_load();
#endif
    const uint32_t *bank = save_work_dwords_at(save_work_active_slot());
    if (bank && (unsigned)g_stage_b4dc < 4u) g_stage_b4dc = bank[0x2cde0/4];
    stage_palette_select(g_stage_b4dc);
    if (mapcol_maptype() != 0) {
        /* Engine LAB_00452a6b: when the destination keeps the same stage
         * (DAT_06a4996c -> sim_stage_load_same) its FUN_0047472c/FUN_00474681
         * pre-room-change pair is skipped.  Reuse live stage collision and
         * water resources instead of re-opening every loose map collision
         * file and reloading the water sprite set on every floor.  A new
         * stage, first load, incomplete previous collision load, partial
         * water load or OPENRECET_NO_STAGE_REUSE reloads as before. */
        int reused = allow_same_stage_reuse &&
            nowloading_stage_resources_reusable(
                sim_stage_load_same(), g_stage_resources_loaded,
                stage_palette_last_load_complete() &&
                stage_palette_loaded_stage() == g_stage_b4dc,
                g_stage_resources_index, g_stage_b4dc) &&
            (vita_room_water_count() == 0 ||
             vita_room_water_loaded() == vita_room_water_count());
        if (!reused) {
            vita_room_water(&video_device);
            stage_palette_load_for_stage();
            if (stage_palette_last_load_complete()) {
                g_stage_resources_index = g_stage_b4dc;
                g_stage_resources_loaded = 1;
            } else {
                g_stage_resources_index = -1;
                g_stage_resources_loaded = 0;
            }
        }
        scene_map_meshes_reset();
        mesh_tex_cache_reset();
        int loaded = scene_map_meshes_load_stage(&video_device, g_stage_b4dc);
        boot_event_durable("{\"event\":\"floor_target\",\"group\":%d,\"index\":%d}", g_scene1_combat_stage_id, stage_gate_get_next());
        boot_event_durable("{\"event\":\"surface\",\"clear\":%u,\"water_frames\":%d,\"water_loaded\":%d}",
                   scene_ingame_clear_argb(),vita_room_water_count(),vita_room_water_loaded());
        int32_t present[100];
        scene1_preload_floor_roster(present);
        scene1_postload_stage_entry_init();
        /* Event spawns may be absent from the ordinary floor roster. */
        for (int i = 0; i < ACTOR_COUNT; ++i) {
            int t = act_geti(&g_actor[i], ACT_TYPE);
            if (!act_geti(&g_actor[i], ACT_INUSE) || (unsigned)t >= ENEMY_COUNT) continue;
            if (g_enemy[t].flags)
                boot_event_durable("{\"event\":\"model\",\"type\":%d,\"index\":%d,\"listed\":%d}",
                           t,g_enemy[t].unknown_24,present[t]);
            present[t] = 1;
        }
        vita_room_floor_sheets(&video_device, present);
        model_render_load(&video_device, present);
        for (int k = 0; model_anchor_file(k); ++k)
            if (model_render_failed(k))
                boot_event_durable("{\"event\":\"model_failed\",\"file\":\"%s\"}", model_anchor_file(k));
        scene_map_meshes_load_dobj(&video_device);
        scene1_walker_dobj_load(&video_device);
        scene_map_meshes_load_misc(&video_device);
        scene1_effects_load_dungeon(&video_device);
        dungeon_hud_load_map(&video_device);
        scene1_dungeon_clear_banner_load(&video_device);
        dungeon_hud_load_faces(&video_device, present);
        dungeon_hud_load_title(&video_device);
        boot_event_durable("{\"event\":\"population\",\"allocated\":%d}", g_actor_alloc_n);
        boot_event_durable("{\"event\":\"dungeon\",\"stage\":%d,\"meshes\":%d,\"width\":%d,\"height\":%d,\"ground\":%d}",
                   g_stage_b4dc, loaded, g_floor_w, g_floor_h, g_mapcol_slot[0].cap);
#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH
        dungeon_bench_note_stage_loaded(g_stage_b4dc);
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
        frame_pipeline_floor_load_end();
#endif
        return;
    }
    vita_room_water(&video_device);
    unload_dungeon();
    stage_init_house();
    stage_palette_load_for_stage();
    scene_map_meshes_reset();
    mesh_tex_cache_reset();
    int meshes = scene_map_meshes_load_house(&video_device);
    vita_hud_panels(&video_device);
    vita_room_street(&video_device, street_disabled);
    scene_table_load_foreground_win32(&video_device);
    scene_walls_load_foreground_win32(&video_device);
    scene_floor_load_foreground_win32(&video_device);
    scene_jutan_load_foreground_win32(&video_device);
    scene1_postload_load_house_phase2_inputs();
    scene1_postload_stage_entry_init();
    scene1_postload_pose_house_standing();
    boot_event_durable("{\"event\":\"house\",\"ground_triangles\":%d,\"meshes\":%d,\"textures\":%d}", g_mapcol_slot[0].cap, meshes, g_mesh_tex_cache.count);
#if defined(VITA_BENCH_SHOP) && VITA_BENCH_SHOP
    dungeon_bench_note_house_loaded();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    frame_pipeline_floor_load_end();
#endif
}

static void load_stage(void)
{
    load_stage_common(0);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    perf_mem_event("stage");
#endif
}

static void load_stage_alt(void)
{
    load_stage_common(1);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
    perf_mem_event("stage");
#endif
}

static int32_t playing = MUSIC_TRACK_NONE;

static void dialogue_sound(const char *path)
{
    (void)audio_play_se_file(path);
}

static void music_gain(int channel, int32_t centibel)
{
    if (channel == AUDIO_FADE_CHANNEL_BGM) vita_music_gain(centibel);
}

static void music_swap(int32_t track)
{
    if (track == playing) return;
    const char *name = audio_bgm_filename(track);
    if (track == MUSIC_TRACK_STOP || track == MUSIC_TRACK_NONE) {
        vita_music_stop();
        playing = MUSIC_TRACK_NONE;
    } else if (name && vita_music_play_path(name, !audio_is_one_shot_track(track))) {
        playing = track;
        audio_fade_apply(AUDIO_FADE_CHANNEL_BGM);
        audio_trace_emit_bgm_swap(track, name);
    }
    boot_event("{\"event\":\"bgm\",\"tick\":%d,\"requested\":%d,\"playing\":%d}",
               (int)g_music.frame_count, (int)track, (int)playing);
}
#if defined(VITA_TIMING_ADAPTER) && VITA_TIMING_ADAPTER
/* Timing adapter integration: one simulation step = input sample ->
 * sim_step_a -> music_step_default (sim_b), paced at 60 Hz independent of
 * presentation.  Deferred asset uploads drain at each simulation-step input
 * callback so loading/scene handoffs keep 60 Hz tick boundaries even when two
 * substeps share one 30 FPS presented frame.  Presentation stays once per
 * main-loop iteration after all due steps. */
static timing_adapter g_vita_timing;
static int g_vita_timing_quit;
static int g_vita_timing_esc_quit;

static int vita_timing_input(void *user)
{
    if (g_vita_timing_quit || g_vita_timing_esc_quit) return 0;
    worker_load_run_deferred();
#if defined(VITA_TEST_REPLAY)
    (void)user;
    return 0; /* replay mask is injected once per presented frame above */
#else
    struct vita_input *in = (struct vita_input *)user;
#if defined(VITA_INPUT_FRAME_LATCH) && VITA_INPUT_FRAME_LATCH
    bool edge = input_vita_tick_sample(in);
#else
    bool edge = input_vita_poll(in);
#endif
#if defined(VITA_START_NO_TITLE_QUIT) && VITA_START_NO_TITLE_QUIT
    if (edge && esc_start_quits(esc_pressed(), g_scene_state))
        g_vita_timing_esc_quit = 1;
#else
    if (edge && esc_pressed() == ESC_RESULT_QUIT)
        g_vita_timing_esc_quit = 1;
#endif
    return edge ? 1 : 0;
#endif
}

static void vita_timing_sim_a(void *user)
{
    (void)user;
    if (g_vita_timing_quit || g_vita_timing_esc_quit) return;
#if (defined(VITA_BENCH_HALL) && VITA_BENCH_HALL) || (defined(VITA_BENCH_SHOP) && VITA_BENCH_SHOP)
    dungeon_bench_area_walk_input();
#endif
    sim_step_a();
    if (g_scene_title_anim.pending_action == SCENE_TITLE_MENU_EXIT) {
        g_scene_title_anim.pending_action = SCENE_TITLE_ACTION_NONE;
        g_vita_timing_quit = 1;
    }
    if (attract_active()) playing = MUSIC_TRACK_NONE;
}

static void vita_timing_sim_b(void *user)
{
    (void)user;
    if (g_vita_timing_quit || g_vita_timing_esc_quit) return;
    music_step_default();
}
#endif

int main(void)
{
#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH
    dungeon_bench_set_logger(dungeon_bench_boot_log);
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
    dungeon_bench_init(NULL);
#else
    dungeon_bench_init(DATA_ROOT "/dungeon_bench.targets");
#endif
#endif
    sceIoMkdir(DATA_ROOT, 0777);
#if !(defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH) && !defined(VITA_TEST_REPLAY)
    /* player build: the event log is only appended to; start it afresh once it
     * is over 4 MB, so that it never fills the memory card */
    {
        SceIoStat log_st;
        if (sceIoGetstat(DATA_ROOT "/startup.jsonl", &log_st) >= 0 && log_st.st_size > 4 * 1024 * 1024)
            sceIoRemove(DATA_ROOT "/startup.jsonl");
    }
#endif
#ifdef VITA_ASYNC_LOG
    /* Startup events stay synchronous until async_log_enable_async() below;
     * fail_startup() drains/joins on its own early return paths. */
    (void)async_log_init(DATA_ROOT "/startup.jsonl", 1);
#endif
#if defined(VITA_MEM_TRACE) && VITA_MEM_TRACE
    mem_trace_vita_init();
#endif
    prewindow_init();
#if (defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH) || defined(VITA_TEST_REPLAY)
    rng_seed(1212);                 /* measuring builds: repeatable runs */
#else
    rng_seed((uint32_t)time(NULL)); /* 0x47bfed: WinMain seeds from the clock */
#endif
    struct recet_ini config;
    if (recet_ini_load(ASSETS "/recet.ini", &config) != 0)
        return fail_startup("config");
    g_usetree = config.usetree;
    g_scene1_sfnouse = config.sfnouse;              /* DAT_0438b1b0 */
    boot_event("{\"event\":\"config\",\"width\":%d,\"height\":%d,\"sound\":%d}",
               config.width, config.height, config.se);

    if (!storage_init_at(ASSETS))
        return fail_startup("archives");

    struct vita_input input;

    bool video = false;
    int result = 1;
    if (!input_vita_init(&input, &config)) {
        fail_startup("controller");
        goto cleanup;
    }
    if (vita2d_init_advanced(4 * 1024 * 1024) < 0) {
        fail_startup("video");
        goto cleanup;
    }
    video = true;
    if (vita_room_shader_init()) {
        fail_startup("surface shader");
        goto cleanup;
    }
    if (!vita_quad_init()) {
        vita_quad_finish();
        boot_event("{\"event\":\"blend_fallback\"}");
    }
    render_quad_state_setup(&video_device);
#if defined(VITA_PORTRAIT_FAST) && VITA_PORTRAIT_FAST
    portrait_fast_page_load(0);   /* before anything else can fill graphics memory */
#endif
    font_init();
    if (!font_atlas_load(NULL)) {
        fail_startup("font");
        goto cleanup;
    }
    g_font_alloc_release_cb = font_slot_release;
    model_anchor_set_reader(mesh_load_read_file);
    tables_load_all();
    int forms = chr_formdata_load();
    int meta = chr_meta_load();
    boot_event("{\"event\":\"characters\",\"forms\":%d,\"meta\":%d}", forms, meta);
    street_disabled = config.toorioff;
    vita_room_load_actors(&video_device);
    boot_event("{\"event\":\"actors_loaded\"}");
    render_quad_init(640);
    int loaded = scene_title_load_assets(&video_device);
    boot_event("{\"event\":\"assets\",\"loaded\":%d}", loaded);
    if (loaded != SCENE_TITLE_TEX_COUNT) {
        fail_startup("texture");
        goto cleanup;
    }

    report_texture(scene_title_get(SCENE_TITLE_TEX_01));
    stage_init_house();
    stage_palette_init_house();
    scene_worldmap_init(&video_device);
    scene_guild_init(&video_device);
    scene_buy_init(&video_device);
    scene_pause_init(&video_device);
    scene_town_event_init(&video_device);
    fade_load_system_texture(&video_device);
    scene_adv_guild_init(&video_device);
    int layers = scene1_overlay_table_load_all();
    int templates = scene1_pfo_parent_table_load_all();
    int textures = sysassets_load_all(&video_device);
    int absent = !g_sysassets.effect_bmp.tex + !g_sysassets.effect_shot_bmp.tex +
                 !g_sysassets.snow_bmp.tex + !g_sysassets.effect_mahi_bmp.tex;
    for (int i = 0; i < layers; ++i)
        if (g_scene1_overlay_layer_filenames[i][0] && !g_scene1_overlay_layer_textures[i]) absent++;
    boot_event("{\"event\":\"fx_assets\",\"layers\":%d,\"templates\":%d,\"textures\":%d,\"missing\":%d}",
               layers, templates, textures, absent);
    scene_table_init(&video_device);
    scene_walls_init(&video_device);
    scene_floor_init(&video_device);
    scene_jutan_init(&video_device);
    scene1_camera_init();
    record_sm_install();
    scene_staff_roll_install();
    worker_load_set_cb(SCENE_STATE_TITLE, scene_title_reinit);
    worker_load_set_cb(SCENE_STATE_INGAME, load_stage);
    /* Stairs use the alternate worker, even when both floors share a
     * palette. Rebuild the layout, collision and roster at the next frame
     * boundary before the simulation resumes. */
    worker_load_set_alt_cb(load_stage_alt);
    scene_state_set_title();
    scene_title_anim_init_fresh(&g_scene_title_anim);
    settings_bind_save_header();
    customer_hearts_open(DATA_ROOT "/customer_hearts.cfg");
    save_io_set_write_dir(DATA_ROOT);
    save_bank_init_all();
    int restored = save_io_try_load(DATA_ROOT "/save.dat", DATA_ROOT "/_save.dat");
    save_work_sync_from_save();
    scene_title_save_t save;
    save_io_scan_for_title_menu(&save);
    scene_title_menu_init(&save, &g_scene_title_menu);
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
    /* Tour build: row 0 is always the direct new-game entry (code 0 or 5),
     * so one confirm press at the title starts the first stop. */
    g_scene_title_menu.default_cursor = 0;
#endif
    g_scene_title_anim.cursor_pos = (uint32_t)g_scene_title_menu.default_cursor;
    title_save_dialog_cursor_snap(212.0f, 270.0f);
    title_save_dialog_cursor_set_visible(0);
    boot_event("{\"event\":\"save\",\"restored\":%d,\"rows\":%d,\"cursor\":%d}", restored, g_scene_title_menu.count, g_scene_title_menu.default_cursor);
    sim_init();
    music_init();
    bool lvab = level_abilities_load(ASSETS "/lvab.dat");
    boot_event("{\"event\":\"level_abilities\",\"status\":\"%s\"}",
               lvab ? "loaded" : "missing");
    bool effects = vita_effects_open(ASSETS "/se.pack");
    if (effects) {
        vita_voice_set_opener(storage_open_loose);
        vita_music_set_opener(storage_open_loose);
        g_ive_se_play_fn = dialogue_sound;
        g_music_swap_fn = music_swap;
        audio_fade_set_apply_hook(music_gain);
    }
    /* recet.ini's se / mu are only written back by the original (0x47a804):
     * the levels are the save header's, 9 / 5 / 9 on a first start. */
#ifdef VITA_TEST_REPLAY
    FILE *audio_flag = fopen(DATA_ROOT "/audio.test", "r");
    if (audio_flag) {
        fclose(audio_flag);
        audio_trace_open(DATA_ROOT "/audio.jsonl");
    }
    struct input_trace replay = {0}, walk = {0};
    unsigned walk_start = 0;
    unsigned trace_from = 0, trace_until = 0, paced = 0;
    FILE *trace = fopen(DATA_ROOT "/frames.test", "r");
    if (trace) {
        if (fscanf(trace, "%u %u %u", &trace_from, &trace_until, &paced) < 2) trace_until = 0;
        fclose(trace);
    }
    FILE *marker = fopen(DATA_ROOT "/step.test", "r");
    int stepping = marker != NULL;
    if (marker) fclose(marker);
    input_trace_load(DATA_ROOT "/boot.jsonl", &replay);
    input_trace_load(DATA_ROOT "/walk.jsonl", &walk);
    boot_event("{\"event\":\"replay\",\"boot\":%u,\"walk\":%u}",
               (unsigned)replay.count, (unsigned)walk.count);
#endif
    shared_profile_init(DATA_ROOT "/shared_profile.bin",
                        DATA_ROOT "/shared_profile.tag");
#ifdef VITA_SIM_COST
    sim_cost_init(sim_cost_emit_boot);
#if defined(VITA_TIMING_ADAPTER) && VITA_TIMING_ADAPTER
    sim_cost_set_adapter_enabled(1);
#endif
#endif
    const frame_sync_ops frame_ops = {
        vita2d_wait_rendering_done,
        font_slot_flush_retired,
    };
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
#if LATE_PRESENT_ENABLED
    (void)frame_ops;
#endif
#endif
#if LATE_PRESENT_ENABLED
    /* All GPU lifecycle transitions route through these callbacks.  In
     * split-swap mode the swap callback is reached from frame_end() after
     * end_drawing() submitted the frame; the finish callback still precedes
     * every CPU write to GPU-visible memory.  In legacy mode the swap stays
     * in the post-sim drain after finish -> retire. */
    const late_present_ops late_ops = {
        late_pair_wait,
        late_pair_retire,
        late_pair_swap,
        vita2d_wait_rendering_done,
    };
    late_present_init(&late_ops);
#endif
#if defined(VITA_TIMING_ADAPTER) && VITA_TIMING_ADAPTER
    const timing_adapter_callbacks timing_cb = {
        .input_poll = vita_timing_input,
        .sim_a      = vita_timing_sim_a,
        .sim_b      = vita_timing_sim_b,
        .render     = NULL, /* main renders once after all due sim ticks */
        .user       = &input,
    };
    timing_adapter_init(&g_vita_timing, &timing_cb);
#endif
#if defined(VITA_PAUSE_EARLY) && VITA_PAUSE_EARLY
    {
        const uint64_t t0 = (uint64_t)sceKernelGetProcessTimeWide();
        const int ok = vita_backdrop_prepare();
        boot_event("{\"event\":\"pause_targets\",\"ok\":%d,\"us\":%u}", ok,
                   (unsigned)((uint64_t)sceKernelGetProcessTimeWide() - t0));
#if defined(VITA_MEM_TRACE) && VITA_MEM_TRACE
        mem_trace_prod_checkpoint(0, "backdrop_prepared");
#endif
    }
#endif
    uint16_t previous = 0;
    int last_line = -1, last_done = 0;
#ifdef VITA_ASYNC_LOG
    async_log_enable_async();
#endif
    for (unsigned frame = 1; ; ++frame) {
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
        frame_pipeline_frame_begin(frame);
#endif
#ifdef VITA_SIM_COST
        /* Before shared_profile_frame_begin so a 120-frame flush/file write
         * lands outside the timed shared-profile frame record. */
        sim_cost_frame_begin(frame, (int32_t)g_scene_state,
                             (int32_t)g_stage_b4dc,
                             (int32_t)mapcol_maptype());
#endif
        shared_profile_frame_begin(frame, (uint32_t)g_scene_state,
                                   (uint32_t)mapcol_maptype(),
                                   (uint32_t)g_stage_b4dc,
                                   g_sim_frame_count);
#ifdef VITA_TEST_REPLAY
        audio_trace_set_frame((int)frame);
#endif
#if defined(VITA_TIMING_ADAPTER) && VITA_TIMING_ADAPTER
#if defined(VITA_INPUT_FRAME_LATCH) && VITA_INPUT_FRAME_LATCH && !defined(VITA_TEST_REPLAY)
        bool start = input_vita_frame_sample(&input);
#else
        bool start = false; /* input sampled per simulation step in adapter */
#endif
#else
#ifdef VITA_SIM_COST
        sim_cost_tick_begin();
#endif
        bool start = input_vita_poll(&input);
#endif
#ifdef VITA_TEST_REPLAY
        if (!(frame % 10) && !sceIoGetstat(DATA_ROOT "/stop.test", &(SceIoStat){0})) {
            result = 0;
#ifdef VITA_SIM_COST
            sim_cost_tick_end();
#endif
            break;
        }
        /* Optional input-only test stepping. The host atomically replaces the
         * trace with its extended prefix. Never serialize pointers or GPU data. */
        if (stepping && replay.count && frame > replay.entries[replay.count-1].frame) {
            boot_event("{\"event\":\"paused\",\"frame\":%u}", frame-1);
            unsigned tries = 0;
            while (++tries <= 3000) {
                sceKernelDelayThread(100000);
                start |= input_vita_poll(&input);
                if (!sceIoGetstat(DATA_ROOT "/stop.test", &(SceIoStat){0})) break;
                struct input_trace next = {0};
                if (input_trace_load(DATA_ROOT "/boot.jsonl", &next) &&
                    next.count && next.entries[next.count-1].frame >= frame) {
                    input_trace_free(&replay);
                    replay = next;
                    break;
                }
                input_trace_free(&next);
            }
#ifdef VITA_SIM_COST
            if (tries > 3000 || !sceIoGetstat(DATA_ROOT "/stop.test", &(SceIoStat){0})) { result = 0; sim_cost_tick_end(); break; }
#else
            if (tries > 3000 || !sceIoGetstat(DATA_ROOT "/stop.test", &(SceIoStat){0})) { result = 0; break; }
#endif
        }
        if (walk_start && walk.count) {
            unsigned tick = frame - walk_start;
            if (tick <= walk.entries[walk.count - 1].frame)
                g_input_state[0].buttons = input_trace_lookup(&walk, tick);
        } else if (replay.count && frame <= replay.entries[replay.count - 1].frame) {
            g_input_state[0].buttons = input_trace_lookup(&replay, frame);
        }
#endif
#if defined(VITA_START_NO_TITLE_QUIT) && VITA_START_NO_TITLE_QUIT
        if (start && esc_start_quits(esc_pressed(), g_scene_state)) {
#else
        if (start && esc_pressed() == ESC_RESULT_QUIT) {
#endif
            result = 0;
#ifdef VITA_SIM_COST
            sim_cost_tick_end();
#endif
            break;
        }
        uint16_t buttons = g_input_state[0].buttons;
        unsigned cursor = g_scene_title_anim.cursor_pos;
        int submenu = g_scene_title_anim.submenu_state;
        unsigned anim = g_scene_title_anim.cursor_anim;
        unsigned row = g_scene_title_anim.submenu_cursor;
        int old_scene = g_scene_state;
        unsigned gen = scene1_intro_dialogue_generation();
        const struct ive_runtime *before = scene1_intro_dialogue_runtime();
        int closing_box = before && before->line_row < 0 && before->box_open == 15;
#if defined(VITA_TIMING_ADAPTER) && VITA_TIMING_ADAPTER
        g_vita_timing_quit = 0;
        g_vita_timing_esc_quit = 0;
#if defined(VITA_PHASE_ALIGN) && VITA_PHASE_ALIGN
        uint64_t timing_now_us = (uint64_t)sceKernelGetProcessTimeWide();
#else
        uint32_t timing_now_ms = (uint32_t)(sceKernelGetProcessTimeWide() / 1000u);
#endif
#ifdef VITA_SIM_COST
#if defined(VITA_PHASE_ALIGN) && VITA_PHASE_ALIGN
        uint32_t timing_due = timing_adapter_frame_us(&g_vita_timing, timing_now_us);
#else
        uint32_t timing_due = timing_adapter_frame(&g_vita_timing, timing_now_ms);
#endif
        {
            timing_adapter_stats ts;
            timing_adapter_get_stats(&g_vita_timing, &ts);
            sim_cost_note_adapter_sample(timing_due, ts.due_steps,
                                         ts.dropped_steps, ts.resync_events,
                                         ts.start_edges, ts.delayed_frames,
                                         ts.multi_step_frames, ts.paused_frames,
                                         ts.virtual_ms);
        }
#else
#if defined(VITA_PHASE_ALIGN) && VITA_PHASE_ALIGN
        (void)timing_adapter_frame_us(&g_vita_timing, timing_now_us);
#else
        (void)timing_adapter_frame(&g_vita_timing, timing_now_ms);
#endif
#endif
        buttons = g_input_state[0].buttons;
#else
        worker_load_run_deferred();
#endif
#if defined(VITA_TIMING_ADAPTER) && VITA_TIMING_ADAPTER
        /* sim_a/sim_b already run per due tick; one-shot title quit checked below. */
#else
        /* Default speed: both simulation callbacks precede the render counters. */
#if (defined(VITA_BENCH_HALL) && VITA_BENCH_HALL) || (defined(VITA_BENCH_SHOP) && VITA_BENCH_SHOP)
        dungeon_bench_area_walk_input();
#endif
        sim_step_a();
#endif
#if defined(VITA_TIMING_ADAPTER) && VITA_TIMING_ADAPTER
        if (g_vita_timing_esc_quit || g_vita_timing_quit) {
            result = 0;
#ifdef VITA_SIM_COST
            sim_cost_tick_end();
#endif
            break;
        }
#else
        /* The shared title simulation posts Exit after its selection animation. */
        if (g_scene_title_anim.pending_action == SCENE_TITLE_MENU_EXIT) {
            g_scene_title_anim.pending_action = SCENE_TITLE_ACTION_NONE;
            result = 0;
#ifdef VITA_SIM_COST
            sim_cost_tick_end();
#endif
            break;
        }
        if (attract_active()) playing = MUSIC_TRACK_NONE;
        music_step_default();
#ifdef VITA_SIM_COST
        sim_cost_tick_end();
#endif
#endif
#ifdef VITA_SIM_COST
        sim_cost_extra_begin(SC_EXTRA_AUDIO_PUMP);
#endif
#ifdef VITA_SIM_COST
        {
            bool pump_ok = vita_music_pump();
            sim_cost_extra_end(SC_EXTRA_AUDIO_PUMP);
            if (!pump_ok) {
                boot_event_durable("{\"event\":\"bgm_error\",\"track\":%d}", (int)playing);
                playing = MUSIC_TRACK_NONE;
            }
        }
#else
        if (!vita_music_pump()) {
            boot_event_durable("{\"event\":\"bgm_error\",\"track\":%d}", (int)playing);
            playing = MUSIC_TRACK_NONE;
        }
#endif
#ifdef VITA_SIM_COST
        sim_cost_extra_begin(SC_EXTRA_LOADING_PUMP);
#endif
        sim_loading_pump();
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
        /* Counter 990 moves once per picture here, so 2 is never skipped. */
        vita_fx_note_step();
#endif
#ifdef VITA_SIM_COST
        sim_cost_extra_end(SC_EXTRA_LOADING_PUMP);
#endif
        int ramp = sim_get_counter_99c();
        if (ramp > 0) {
            ++ramp;
            if (sim_get_mode_9a0() == 0) {
                if (ramp == 20) ramp = 0;
            } else if (ramp > 12) ramp = 12;
            sim_set_counter_99c(ramp);
        }
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
        dungeon_bench_dungeon_tour_frame(frame);
#endif
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
#if defined(VITA_WIDE_SERVICE) && VITA_WIDE_SERVICE
        /* The shop stays wide while the store is open (cc08 4) and through its
         * fades.  The d3e loads of a session (its own and one at every
         * customer) raise only the secondary gate, and the room keeps being
         * drawn, so they do not drop the wide picture; a primary load draws no
         * room and does.  A story scene (busy: from its load to its settle
         * tick) stays 4:3. */
#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
        /* With VITA_WIDE_STORY only a painted picture on screen is 4:3.  The
         * load bracket and the settle tick show the room and stay wide, so the
         * shape changes on the cut itself. */
#endif
        const int service_shop = g_scene_state == SCENE_STATE_INGAME && mapcol_maptype() == 0;
        const int service_now = service_shop &&
            (player_ctrl_cc08() == 4 || customer_service_active());
#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
        const int service_story = scene1_intro_dialogue_painted();
        const int service_load = service_now || scene1_intro_dialogue_busy() ||
                                 scene1_intro_dialogue_loading();
#else
        const int service_story = scene1_intro_dialogue_busy() ||
                                  scene1_intro_dialogue_loading();
#endif
        const int service_wide = service_shop && !service_story;
#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
#define WIDE_LOADING (nowloading_primary_active() || (nowloading_is_active() && !(service_load && service_wide)))
#else
#define WIDE_LOADING (nowloading_primary_active() || (nowloading_is_active() && !(service_now && service_wide)))
#endif
#define WIDE_FADING  (g_fade_phase != 0 && !service_wide)
#else
#define WIDE_LOADING (nowloading_primary_active() || nowloading_is_active())
#define WIDE_FADING  (g_fade_phase != 0)
#endif
        int wide_frame = vita_wide_world_eligible(
            g_scene_state == SCENE_STATE_INGAME ? 1 : 0,
            (int)mapcol_maptype(),
            WIDE_LOADING ? 1 : 0,
#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
            (service_shop ? service_story : scene1_intro_dialogue_active()) ? 1 : 0,
#else
            (scene1_intro_dialogue_active() || scene1_intro_dialogue_covers_screen()) ? 1 : 0,
#endif
            WIDE_FADING ? 1 : 0,
            ramp != 0 ? 1 : 0,
            0, 0);
#undef WIDE_LOADING
#undef WIDE_FADING
#if defined(VITA_WIDE_SERVICE) && VITA_WIDE_SERVICE
        if (service_now && service_story)
            wide_frame = 0;
#else
        /* The customer-service haggle is a fixed 4:3 staged composition
         * (curtain bars, 512x512 speakers, 4:3 overlay/hit layout).  Keep it
         * in the stock 4:3 mode with opaque side bars instead of showing a
         * narrowed cutscene over a live wide shop.  Wide-only guard: 4:3
         * builds never execute this block. */
        if (wide_frame && mapcol_maptype() == 0 &&
            (player_ctrl_cc08() == 4 || customer_service_active()))
            wide_frame = 0;
#endif
        /* Install the frame's mode before room preparation: VITA_PREP_OVERLAP
         * records the current frame's room-specific prep keyed on it. */
        vita_wide_world_set_active(wide_frame);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        {   /* test builds: every change between a wide and a 4:3 picture */
            static int last_wide = -1;
            if (wide_frame != last_wide) {
                last_wide = wide_frame;
                boot_event("{\"event\":\"wide\",\"on\":%d,\"frame\":%u,\"scene\":%d,\"map\":%d,\"cc08\":%d,\"fade\":%d,\"ramp\":%d,\"load\":%d%d,\"talk\":%d%d}",
                    wide_frame, frame, (int)g_scene_state, (int)mapcol_maptype(), (int)player_ctrl_cc08(), (int)g_fade_phase, (int)ramp,
                    !!nowloading_primary_active(), !!nowloading_is_active(),
                    !!scene1_intro_dialogue_busy(), !!customer_service_active());
            }
        }
#endif
#endif
#if defined(VITA_SHOP_CAMERA) && VITA_SHOP_CAMERA
        {
            /* Numeric camera telemetry: one change-only startup.jsonl
             * line while the shop camera hint is shown.  Mode is the
             * effective char_mode (0 stock, 2 lower); it changes only after
             * a Triangle press in free shop walking. */
            static int s_shop_camera_logged = -1;
            if (scene1_camera_shop_hint_gate()) {
                int shop_camera_mode = scene1_camera_shop_session_mode();
                if (shop_camera_mode != s_shop_camera_logged) {
                    boot_event("{\"event\":\"shop_camera\",\"schema\":\"shop_camera.v1\",\"mode\":%d,\"frame\":%u}",
                               shop_camera_mode, frame);
                    s_shop_camera_logged = shop_camera_mode;
                }
            }
        }
#endif
#if defined(VITA_MEM_TRACE) && VITA_MEM_TRACE
        mem_trace_prod_frame(frame, (int)g_scene_state, mapcol_maptype(),
                             (int)g_stage_b4dc,
                             (nowloading_primary_active() || nowloading_is_active() ||
                              worker_load_busy() || worker_load_busy_secondary()) ? 1u : 0u);
#endif
        if (old_scene != g_scene_state || gen != scene1_intro_dialogue_generation() || frame % 180 == 0)
            boot_event("{\"event\":\"scene\",\"id\":%d,\"script\":%u,\"line\":%d,\"frame\":%u}",
                       g_scene_state, scene1_intro_dialogue_generation(),
                       scene1_intro_dialogue_line_present(), frame);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        if (old_scene != g_scene_state || frame % 180 == 0) perf_mem_event("scene");
#endif
        const struct ive_runtime *dialog = scene1_intro_dialogue_runtime();
        /* Turbo consumes 80 internal steps. A close and the next line can
         * share a tick. Preserve the frame body only across that handoff. */
        video_device.bridge_dialogue_box = closing_box && (buttons & 0x60) == 0x40 &&
            gen == scene1_intro_dialogue_generation() && old_scene == g_scene_state &&
            dialog && dialog->box_open == 0 && dialog->line_row >= 0;
        if (dialog && dialog->line_row >= 0 && dialog->revealed && dialog->dwell >= 15 &&
            dialog->line_idx != last_line) {
            last_line = dialog->line_idx;
            boot_event("{\"event\":\"dialogue\",\"group\":%d,\"sub\":%d,\"index\":%d}",
                       dialog->script_group, dialog->script_sub, last_line);
        }
        if (scene1_intro_dialogue_done() && !last_done) {
            last_done = 1;
#ifdef VITA_TEST_REPLAY
            walk_start = frame + 1;
#endif
            boot_event("{\"event\":\"free_roam\",\"scene\":%d,\"frame\":%u}", g_scene_state, frame);
        }
        if (submenu != g_scene_title_anim.submenu_state ||
            anim != g_scene_title_anim.cursor_anim || row != g_scene_title_anim.submenu_cursor)
            boot_event("{\"event\":\"menu\",\"submenu\":%d,\"slide\":%u,\"row\":%u}",
                       g_scene_title_anim.submenu_state, g_scene_title_anim.cursor_anim,
                       g_scene_title_anim.submenu_cursor);
        if (cursor != g_scene_title_anim.cursor_pos)
            boot_event("{\"event\":\"cursor\",\"row\":%u}", g_scene_title_anim.cursor_pos);
        if (buttons != previous) {
            boot_event("{\"event\":\"input\",\"buttons\":%u,\"frame\":%u}", buttons, frame);
            previous = buttons;
        }
        unsigned background = g_scene_state == SCENE_STATE_INGAME ? scene_ingame_clear_argb() : 0xff17f0ffu;
        shared_profile_mark(SHARED_PROFILE_SIM);
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
        /* CPU room preparation for this frame runs while frame N-1's GPU
         * work is still in flight, before the stock finish -> retire -> swap
         * pair below.  Only a free prep owner bank and CPU caches
         * are written; GXM submission happens in vita_draw_room() after the
         * pair and after vita_surface_frame_begin() reset the live pools. */
        if (g_scene_state == SCENE_STATE_INGAME && !nowloading_primary_active() &&
            !scene1_intro_dialogue_covers_screen())
            (void)vita_room_prepare(config.nolight, config.nolight_s, frame);
        else
            vita_room_prep_clear();
#endif
#if defined(VITA_FAST_PAUSE_PRELOAD) && VITA_FAST_PAUSE_PRELOAD
        /* Pause-sprite preload.  Runs before the existing
         * finish -> retire -> swap pair, so its tiny bounded chunk of
         * main-thread row copy / one GPU staging callback overlaps the
         * already-waiting previous frame (no new GPU thread, no cadence or
         * presentation change).  Self-gated to settled non-title scenes and
         * complete/disabled after the 20 fixed slots are attempted. */
        scene_pause_preload_poll();
#endif
#if defined(VITA_PAUSE_EARLY) && VITA_PAUSE_EARLY
        {
            scene_pause_early_info pe;
            if (scene_pause_early_event(&pe)) {
                boot_event("{\"event\":\"pause_early\",\"phase\":%d,\"frame\":%u,"
                           "\"scene\":%d,\"done_mask\":%u,\"failed_mask\":%u,"
                           "\"worker_fills\":%u,\"main_fills\":%u,"
                           "\"worker_fill_us\":%llu,\"main_fill_us\":%llu,"
                           "\"begin_us\":%llu,\"max_poll_us\":%u,\"drain_us\":%u,"
                           "\"elapsed_us\":%llu,\"free_user\":%d,\"free_cdram\":%d}",
                           pe.phase, frame, (int)g_scene_state,
                           pe.stats.done_mask, pe.stats.failed_mask,
                           pe.stats.worker_fills, pe.stats.main_fills,
                           (unsigned long long)pe.stats.worker_fill_us,
                           (unsigned long long)pe.stats.main_fill_us,
                           (unsigned long long)pe.stats.begin_us,
                           pe.stats.max_poll_us, pe.stats.drain_us,
                           (unsigned long long)pe.elapsed_us,
                           pe.free_user, pe.free_cdram);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
                perf_mem_event(pe.phase == SCENE_PAUSE_EARLY_STARTED ? "pause_start" : "pause_ready");
                { uint8_t x = 0; const int r = retail_image_byte(0x9650000u, &x);
                  boot_event("{\"event\":\"exe\",\"found\":%d,\"byte\":%d}", r, (int)x); }
#endif
#if defined(VITA_MEM_TRACE) && VITA_MEM_TRACE
                mem_trace_prod_checkpoint(frame,
                    pe.phase == 1 ? "preload_start" :
                    pe.phase == 2 ? "preload_ready" :
                    pe.phase == 3 ? "preload_drained" : "preload_unavailable");
#endif
            }
        }
#endif
        /* With FRAME_SYNC_DEFER==1 the previous frame's completion
         * wait and retired-font flush move here, after the sim block and
         * immediately before the transient pools are reset.  With 0 this
         * is a no-op.  Either way the presentation stays in
         * frame_sync_end() below.  With VITA_LATE_PRESENT the previous
         * frame's deferred completion runs here, before any pool/framebuffer
         * reuse: split-swap mode performs finish -> retire (the display swap
         * was already enqueued at the previous frame_end); legacy mode
         * performs the stock-order finish -> retire -> swap pair. */
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
        if (frame_pipeline_is_active() &&
            (old_scene != g_scene_state ||
             worker_load_busy() || worker_load_busy_secondary() ||
             nowloading_is_active() || nowloading_primary_active() ||
             g_pause_action != 0))
            frame_pipeline_fallback();
#endif
#if LATE_PRESENT_ENABLED
        late_present_after_sim();
#else
        frame_sync_after_sim(&frame_ops, FRAME_SYNC_DEFER, frame);
#endif
        shared_profile_mark(SHARED_PROFILE_RECLAIM);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        perf_part(99);
#endif
        vita_surface_frame_begin();
        int carried = vita_backdrop_begin(ramp, g_pause_action, config.sfnouse == 1);
        int capture = vita_fx_begin(ramp, config.sfnouse || carried != 0,
            sim_get_counter_990(), sim_get_counter_994(), sim_get_threshold94());
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
        /* The snapshot of a rising special object keeps the wide picture. */
        if (wide_frame && vita_fx_drops_wide(carried, capture)) {
#else
        if (wide_frame && (carried > 0 || capture > 0)) {
#endif
            wide_frame = 0;
            vita_wide_world_set_active(0);
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
            vita_room_prep_clear();
#endif
        }
#endif
#if defined(VITA_WIDE_CORNER_HUD) && VITA_WIDE_CORNER_HUD
        /* Arm the corner HUD shift only on unobstructed wide gameplay
         * frames.  Menus/item windows, scripted/cinematic cameras, the
         * dialogue busy bracket and the 4:3-safe overlays keep the stock HUD
         * composition (and avoid colliding with unshifted 4:3 hints/panels).
         * The blue scrolling floor-event / news banner uses
         * the shared sim timer g_news_ticker_timer.  It is a full-bleed
         * wide overlay, not a 4:3 menu: while it scrolls, the shifted
         * corner HUD groups (clock/money, HP/SP, minimap/floor) must stay
         * put instead of snapping inward and back.
         * floor_event_active(0x10) is a persistent floor-event
         * predicate (it only selects the Pass-1 shade intensity for the whole
         * floor), not a modal screen.  Gating the corner HUD on it forced the
         * stock 4:3 composition for an entire floor whenever that event was
         * rolled, even though the HUD continued drawing.
         * g_pause_action is latched on pause open (0 ESC, 1
         * day-end summary, 2 dungeon results) and is not cleared when the
         * action-1/2 summaries close into free roam (it is reset only by
         * pause_sm_reset at scene teardown).  It is therefore not a truthful
         * HUD disarm: while a pause/summary is actually on screen the scene
         * state or the 99c ramp already makes wide_frame zero. */
        int corner_hud_frame = wide_frame;
        if (corner_hud_frame &&
            (player_ctrl_cc08() != 1 ||
             player_ctrl_cc04() != 0 ||
             stage_load_pulse_get_active() != 0 ||
             stage_load_pulse_get_counter() != 0 ||
             g_scene1_camera_stage_class != 0 ||
#if defined(VITA_WIDE_STORY) && VITA_WIDE_STORY
             /* a scene over the wide shop leaves the corners where they are */
             (scene1_intro_dialogue_busy() && mapcol_maptype() != 0) ||
#else
             scene1_intro_dialogue_busy() ||
#endif
             g_scene1_ingame_transition_flag != 0 ||
             g_scene1_ingame_skip_flag != 0 ||
             choice_box_active() ||
             title_save_dialog_get_active_counter() > 0 ||
             scene1_hud_letterbox_height() != 0.0f ||
             (scene1_tutorial_dispatch_iv2_beat_active() &&
              scene1_tutorial_dispatch_iv2_beat_ctr() < 0x8c) ||
             (mapcol_maptype() >= 1 &&
              (g_floor_end_timer > 0 || g_title_banner > 0 ||
               g_dat_0438b8b8 > 0 ||
               PW(0x56db104u).i != 0))))
            corner_hud_frame = 0;
        vita_wide_corner_hud_frame_begin(corner_hud_frame);
#endif
        if (capture < 0) boot_event_durable("{\"event\":\"fx_capture_error\",\"frame\":%u}", frame);
        if (carried <= 0 && capture <= 0) {
            if (carried < 0) boot_event_durable("{\"event\":\"backdrop_error\",\"frame\":%u}", frame);
            vita2d_set_clear_color(RGBA8((background>>16)&255, (background>>8)&255, background&255, 255));
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
            frame_pipeline_start_drawing();
#else
            vita2d_start_drawing();
#endif
            vita_clear_target();
        }
        if (g_scene_state == SCENE_STATE_TITLE)
            scene_title_render(&video_device, &g_scene_title_menu, &g_scene_title_anim);
        else {
            if (g_scene_state == 2 || g_scene_state == 7) {
                render_quad_state_setup(&video_device);
                if (g_sysassets.system_bmp.tex) {
                    const float dst[4] = { 0.0f, 0.0f, 640.0f, 480.0f };
                    const float src[4] = { 0.0f, 0.0f, 7.0f, 7.0f };
                    render_quad_bind(&video_device, &g_sysassets.system_bmp);
                    render_quad_add(dst, src, g_sysassets.system_bmp.width,
                                    g_sysassets.system_bmp.height, 0xff000000u);
                    render_quad_flush(&video_device);
                }
                if (g_scene_state == 7 && scene_ending_picker_up())
                    pause_save_picker_render(&video_device);
                choice_box_draw(&video_device);
                title_save_dialog_cursor_render(&video_device);
                title_save_dialog_render(&video_device);
            }
            if (g_scene_state >= 13 && g_scene_state <= 16 && !scene1_intro_dialogue_covers_screen())
                scene_town_event_render(&video_device);
            if (g_scene_state == 11 && !scene1_intro_dialogue_covers_screen())
                scene_adv_guild_render(&video_device);
            /* exe 0x454ae6..0x454bd6, the same for every scene but the dungeon and the
             * shop: a dialogue with its own background hides the scene; then the
             * blackout, then the dialogue. */
            if (g_scene_state == 6) {
                if (!scene1_intro_dialogue_covers_screen())
                    scene_guild_render(&video_device);
                scene1_fx_screen_blackout(&video_device);
                scene1_dialogue_draw(&video_device);
                if (!scene1_intro_dialogue_busy()) {
                    render_quad_state_setup(&video_device);
                    scene1_top_hud_render(&video_device);
                    if (frame % 20 == 0) {
                        const uint32_t *bank = save_work_dwords_at(save_work_active_slot());
                        boot_event("{\"event\":\"guild\",\"variant\":%d,\"mode\":%d,\"cursor\":%d,\"gold\":%u,\"owned\":%d,\"price\":%d,\"qty\":%d,\"item\":%d,\"slide\":%d,\"frame\":%u}",
                                   scene_guild_variant(), *scene_guild_dbg_va(0x9642c00u),
                                   *scene_guild_dbg_va(0x9642c04u), bank ? bank[SAVE_BANK_FIELD_GOLD] : 0,
                                   bank ? display_menu_owned_count(bank) : 0,
                                   *scene_guild_dbg_va(0x9642c60u), *scene_guild_dbg_va(0x9642c5cu),
                                   display_menu_selected(), display_menu_slide(), frame);
                    }
                }
            }
            if (g_scene_state == SCENE_STATE_WORLDMAP) {
                if (!scene1_intro_dialogue_covers_screen()) {
                    scene_worldmap_render(&video_device);
                    render_quad_state_setup(&video_device);
                    scene1_top_hud_render(&video_device);
                    title_save_dialog_cursor_render(&video_device);
                }
                /* iv12_20, the scene on the way home after the Lapis clear, plays here */
                scene1_fx_screen_blackout(&video_device);
                scene1_dialogue_draw(&video_device);
                if (frame % 20 == 0)
                    boot_event("{\"event\":\"town\",\"sel\":%d,\"destinations\":%d,\"frame\":%u}",
                               scene_worldmap_sel_dest(), scene_worldmap_dest_count(), frame);
            }
            if (g_scene_state == SCENE_STATE_INGAME && !nowloading_primary_active()) {
                if (!scene1_intro_dialogue_covers_screen()) {
                    shared_profile_room_begin();
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        perf_part(0);
#endif
                    int draws = vita_draw_room(config.nolight, config.nolight_s);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        perf_part(8);
#endif
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
                    /* The room draw and its prepared state both used
                     * this mode; key the 2D clip and end-of-frame borders
                     * to the mode actually active for the room draw. */
                    wide_frame = vita_wide_world_active();
                    vita_wide_world_set_active(0);
#endif
                    shared_profile_room_end();
                    {
                        /* Read the room stats immediately after the room
                         * draw so a frame without a room draw cannot log
                         * the previous frame's stale numbers. */
                        const struct room_stats *profile_stats = vita_room_stats();
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
                        (void)profile_stats;
#endif
                        shared_profile_resources(profile_stats->surface_bytes,
                                                 profile_stats->surface_pages);
                    }
#ifdef VITA_TEST_REPLAY
                    static int reported_model;
                    int model_slot=vita_party_model_slot(&g_party);
                    if (model_slot>=0 && !reported_model) {
                        boot_event("{\"event\":\"party_model_candidate\",\"slot\":%d,\"model\":%d,\"stage\":%d,\"frame\":%u}",
                                   model_slot,g_party.recs[model_slot][0],g_stage_b4dc,frame);
                    }
                    reported_model=model_slot>=0;
                    if (vita_room_stats()->sky_candidate)
                        boot_event("{\"event\":\"sky_sprite_candidate\",\"stage\":%d,\"frame\":%u}",
                                   g_stage_b4dc, frame);
                    if (frame % 10 == 0) {
                        const struct room_stats *a = vita_room_stats();
                        boot_event("{\"event\":\"fx_draws\",\"frame\":%u,\"draws\":%d,\"gradients\":%d,\"errors\":%d,\"shadows\":%d,\"prepass\":%d}",
                                   frame, a->effect_draws, a->effect_gradients, a->effect_errors,
                                   a->shadow_draws, a->prepass_draws);
                        boot_event("{\"event\":\"materials\",\"frame\":%u,\"base\":%d,\"tga\":%d,\"water\":%d,\"light\":%d,\"surface_bytes\":%u,\"surface_pages\":%u,\"pool_free\":%u,\"errors\":%d}",
                                   frame, a->material_draws[0], a->material_draws[1],
                                   a->material_draws[2], a->material_draws[3],
                                   a->surface_bytes, a->surface_pages, vita2d_pool_free_space(),
                                   a->draw_errors + a->sampler_errors + (draws < 0));
                    }
                    if (!mapcol_maptype() && frame % 10 == 0) {
                        const struct room_stats *a = vita_room_stats();
                        boot_event("{\"event\":\"street\",\"frame\":%u,\"sky\":%d,\"candidates\":%d,\"drawn\":%d,\"missing\":%d,\"customers\":%d,\"customers_drawn\":%d}",
                                   frame,a->sky,a->street_candidates,a->street_drawn,a->missing_textures,
                                   a->customer_candidates,a->customers_drawn);
                    }
                    if (mapcol_maptype() && frame % 10 == 0) {
                        const struct room_stats *a = vita_room_stats();
                        boot_event("{\"event\":\"objects\",\"frame\":%u,\"visible\":%d,\"drawn\":%d,\"missing\":%d,\"culled\":%d,\"cull_state_updates\":%d,\"cull_state_changes\":%d,\"types\":%u,\"missing_types\":%u}",
                                   frame,a->object_visible,a->object_drawn,a->object_missing,
                                   a->object_culled,a->object_cull_state_updates,
                                   a->object_cull_state_changes,
                                   a->object_types,a->object_missing_types);
                        if (a->failed_slot)
                            boot_event("{\"event\":\"missing_slot\",\"slot\":%d}", a->failed_slot - 1);
                        boot_event("{\"event\":\"actors\",\"frame\":%u,\"active\":%d,\"in_view\":%d,\"drawn\":%d,\"missing\":%d,\"models\":%d,\"sky\":%d,\"model_status\":%d,\"sampler_errors\":%d,\"missing_textures\":%d,\"skipped_lights\":%d,\"draw_errors\":%d}",
                                   frame,a->active,a->in_view,a->drawn,a->missing,a->models,a->sky,a->model_status,
                                   a->sampler_errors,a->missing_textures,a->skipped_lights,a->draw_errors);
                    }
#endif
                    /* model anchors are updated per simulation step (sim.c). */
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
                    if (vita_wide_world_should_clip(wide_frame))
                        (void)vita_wide_world_clip_begin();
#endif
                    scene1_hud_render(&video_device);
                    scene1_day_card_render(&video_device);
                    scene1_dungeon_flash_render(&video_device);
                    if (!scene1_intro_dialogue_active() && g_scene1_ingame_transition_flag != 1 &&
                        g_scene1_ingame_skip_flag != 1)
                        dungeon_hud_got_item(&video_device);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        perf_part(9);
#endif
                    vita_screen_particles();
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        perf_part(10);
#endif
#ifdef VITA_TEST_REPLAY
                    if ((last_done || mapcol_maptype()) && (frame % 30 == 0 || buttons != 0))
                        boot_event("{\"event\":\"room\",\"draws\":%d,\"party\":%d,\"frame\":%u,\"emote\":%d,\"x\":%.4f,\"y\":%.4f,\"z\":%.4f}",
                                   draws, vita_room_party_count(), frame,
                                   player_ctrl_emote_level() ? player_ctrl_emote_type() : -1, g_scene1_player_pos[0], g_scene1_player_pos[1], g_scene1_player_pos[2]);
#else
                    if (draws < 0 && frame % 30 == 0)
                        boot_event_durable("{\"event\":\"room_error\",\"frame\":%u}", frame);
#endif
                }
                scene1_fx_screen_blackout(&video_device);
                scene1_dialogue_draw(&video_device);
            }
            if (g_scene_state == 2 || g_scene_state == 7 ||
                g_scene_state == 11 || (g_scene_state >= 13 && g_scene_state <= 16)) {
                scene1_fx_screen_blackout(&video_device);
                scene1_dialogue_draw(&video_device);
            }
        }
        vita_quad_batch_flush();
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        perf_part(11);
#endif
        scene1_fx_overlays(&video_device);
        vita_quad_batch_flush();
        if (vita_fx_end()) vita_surface_target_finished();
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        perf_part(12);
#endif
        if (g_scene_state == SCENE_STATE_INGAME && !nowloading_primary_active() &&
            !scene1_intro_dialogue_active() && (g_scene1_ingame_transition_flag == 1 ||
            g_scene1_ingame_skip_flag == 1))
            dungeon_hud_got_item(&video_device);
        if (g_scene_state == 9 && ramp > 3 && ramp <= 12 && !nowloading_is_active()) {
            if (g_pause_action == 1)
                day_end_render(&video_device);
            if (g_pause_action == 0) {
                pause_menu_render(&video_device);
                if (frame % 10 == 0 || buttons)
                    boot_event("{\"event\":\"pause\",\"row\":%d,\"entry\":%d,\"slide\":%d,\"slot\":%d,\"phase\":%d,\"frame\":%u}",
                               g_pause_sel, g_pause_sel >= 0 && g_pause_sel < g_pause_count ? g_pause_entries[g_pause_sel] : -1,
                               g_pause_sub_anim, g_pause_save_cursor, g_pause_save_phase, frame);
            }
            if (g_pause_action != 0 && g_pause_action != 1)
                dungeon_results_render(&video_device);
            if (scene1_intro_dialogue_gate() == 1) scene1_dialogue_draw(&video_device);
        }
        if (g_scene_state == SCENE_STATE_INGAME || (ramp > 3 && ramp <= 12))
            scene1_dungeon_clear_banner_render(&video_device);
        fade_render(&video_device);
        nowloading_render(&video_device);
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        perf_part(13);
#endif
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
        /* Tour build: no FPS counter overlay (only the stop line below). */
#else
#ifdef VITA_TEST_REPLAY
        if (config.dispfps == 0 && !replay.count)
            scene1_fps_render(&video_device);
#else
        if (config.dispfps == 0)
            scene1_fps_render(&video_device);
#endif
#endif
        vita_quad_batch_flush();
#if defined(VITA_PERF_TEXT) && VITA_PERF_TEXT
        perf_text_draw(&video_device);
#endif
        if (attract_active()) attract_draw();
#if defined(VITA_WIDE_CORNER_HUD) && VITA_WIDE_CORNER_HUD
        vita_wide_corner_hud_frame_end();
#endif
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
        /* Restore the baseline clip state before the bars/replay overlay. */
        vita_wide_world_clip_end();
#endif
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
        {
            char tour_text[DUNGEON_TOUR_TEXT_MAX];
            if (g_scene_state == SCENE_STATE_INGAME &&
                dungeon_bench_tour_overlay_text(tour_text, (int)sizeof tour_text)) {
                render_quad_state_setup(&video_device);
                (void)font_draw_text(&video_device, 24.0f, 20.0f, tour_text,
                                     0xffffffffu, 0.8f);
                vita_quad_batch_flush();
            }
        }
#endif
        /* Borders and replay bits must be opaque even after additive FX. */
        vita2d_set_blend_mode_add(0);
        vita_depth_set(0,0);
        /* Cover 3D geometry and sliding panels outside the 4:3 viewport. */
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
        if (vita_wide_world_should_paint_bars(wide_frame)) {
#endif
#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH
#if defined(VITA_DUNGEON_TOUR) && VITA_DUNGEON_TOUR
        /* Dungeon tour: side bars must be black like normal play. */
        const unsigned bar = RGBA8(0, 0, 0, 255);
#else
        /* Benchmark builds only: blue bars show that this is not a
         * normal build. */
        const unsigned bar = RGBA8(17, 25, 40, 255);
#endif
#else
        const unsigned bar = RGBA8(0, 0, 0, 255);   /* OLED off */
#endif
        vita2d_draw_rectangle(0, 0, 117, 544, bar);
        vita2d_draw_rectangle(843, 0, 117, 544, bar);
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
        }
#endif
#ifdef VITA_TEST_REPLAY
        int stamp = replay.count && frame >= trace_from && frame <= trace_until;
        if (stamp) {
            /* Replay only. Sync word and tick fit above the video border checks. */
            unsigned code = (0xa5u << 16) | (frame & 0xffffu);
            for (unsigned bit = 0; bit < 24; ++bit)
                vita2d_draw_rectangle(120 + 8*bit, 0, 8, 6, (code >> bit) & 1 ? 0xffffffff : 0xff000000);
            int alpha = 0;
            float sx, sy;
            if (dialog && dialog->box_open > 0)
                ive_box_scale(dialog->box_open, &sx, &sy, &alpha, dialog->line_row < 0);
            boot_event("{\"event\":\"stamp\",\"frame\":%u,\"box\":%d,\"row\":%d,\"mode\":%d,\"alpha\":%d,\"bridge\":%d,\"usec\":%u}",
                       frame, dialog ? dialog->box_open : 0, dialog ? dialog->line_row : -1,
                       dialog ? dialog->scene.box_pos_mode : 0, alpha, video_device.bridge_dialogue_box,
                       (unsigned)sceKernelGetProcessTimeWide());
        }
#endif
        if (vita_surface_errors())
            boot_event_durable("{\"event\":\"ui_errors\",\"frame\":%u,\"errors\":%u}",frame,vita_surface_errors());
        shared_profile_pool_sample((uint32_t)vita2d_pool_free_space());
        shared_profile_mark(SHARED_PROFILE_DRAW);
        vita2d_end_drawing();
        shared_profile_mark(SHARED_PROFILE_END);
        {
            gxm_guard_report gx;
            if (gxm_guard_take(&gx))
                boot_event_durable("{\"event\":\"gxm_error\",\"frame\":%u,\"scene\":%d,\"ramp\":%d,"
                           "\"begin\":[%u,%d,%d],\"end\":[%u,%d,%d],\"vertex_reserve\":[%u,%d,%d],"
                           "\"fragment_reserve\":[%u,%d,%d]}",
                           frame, g_scene_state, sim_get_counter_99c(),
                           gx.failures[GXM_GUARD_BEGIN_SCENE], gx.first_error[GXM_GUARD_BEGIN_SCENE], gx.last_error[GXM_GUARD_BEGIN_SCENE],
                           gx.failures[GXM_GUARD_END_SCENE], gx.first_error[GXM_GUARD_END_SCENE], gx.last_error[GXM_GUARD_END_SCENE],
                           gx.failures[GXM_GUARD_RESERVE_VERTEX], gx.first_error[GXM_GUARD_RESERVE_VERTEX], gx.last_error[GXM_GUARD_RESERVE_VERTEX],
                           gx.failures[GXM_GUARD_RESERVE_FRAGMENT], gx.first_error[GXM_GUARD_RESERVE_FRAGMENT], gx.last_error[GXM_GUARD_RESERVE_FRAGMENT]);
#ifdef VITA_SHARED_PROFILE
            {
                unsigned gxm_total = 0;
                for (int gi = 0; gi < GXM_GUARD_CALLS; ++gi)
                    gxm_total += gx.failures[gi];
                shared_profile_failures(vita_surface_errors(), gxm_total);
            }
#endif
        }
        /* The next start_drawing resets the shared vertex and index pool.
         * Keep it intact until GXM has consumed every draw, including the bars. */
        /* frame_sync_end does the baseline wait/retire; the deferred build
         * already did them at the reuse point.  The direct swap below is
         * unconditional: exactly one presentation per completed frame. */
#if LATE_PRESENT_ENABLED
        /* This frame's GPU work has been submitted by end_drawing() above.
         * Split-swap mode enqueues presentation now (display queue syncs to
         * GPU completion through libvita2d's GXM sync objects) and defers
         * only finish -> retire to the next iteration's post-simulation
         * point, before any resource or buffer reuse.  Legacy mode defers
         * finish -> retire -> swap together.  Either way no wait or retire
         * runs before the pools are reused, and exactly one swap is issued
         * per drawn frame. */
        late_present_frame_end();
#else
        frame_sync_end(&frame_ops, FRAME_SYNC_DEFER);
        vita2d_swap_buffers();
        shared_profile_mark(SHARED_PROFILE_SWAP);
#endif
#ifdef VITA_FPS_PROFILE
        /* After presentation, outside every timed span. */
        if (++g_fps_profile.frames >= FPS_PROFILE_WINDOW) fps_profile_flush(frame);
#endif
        scene1_fps_tick((uint32_t)(sceKernelGetProcessTimeWide() / 1000u));
#ifdef VITA_TEST_REPLAY
        if (replay.count && frame % 10 == 0 && g_scene_state == 1 && player_ctrl_cc08() == 4) {
            struct cs_render_state cs = {0};
            customer_service_get_render_state(&cs);
            boot_event("{\"event\":\"customer\",\"frame\":%u,\"pc\":%d,\"step\":%d,\"active\":%d,\"bargain\":%d,\"ask\":%d,\"base\":%d,\"cursor\":%d,\"digit\":%d,\"choice\":%d,\"phase\":%d,\"line\":%d,\"ready\":%d,\"mode\":%d,\"item\":%d}",
                       frame, customer_service_b604(), customer_service_b534(), cs.cs_active, customer_service_bargain_active(), cs.price_ask, cs.price_base,
                       cs.price_cursor, cs.b560, cs.b540, customer_service_b608(), cs.line != NULL, cs.b55c, cs.b5a8, cs.b5a4);
        }
        if (replay.count && frame % 10 == 0) {
            const uint32_t *w = save_work_dwords_at(save_work_active_slot());
            if (w)
                boot_event("{\"event\":\"state\",\"frame\":%u,\"scene\":%d,\"day\":%u,\"gold\":%u,\"bag\":%u,\"displayed\":%d,\"cc08\":%d,\"cc04\":%d,\"col\":%d,\"row\":%d,\"x\":%.3f,\"z\":%.3f,\"script\":%d,\"line\":%d,\"slide\":%d,\"item\":%d}",
                           frame, g_scene_state, w[SAVE_BANK_FIELD_CARD_DAY]+1, w[SAVE_BANK_FIELD_GOLD],
                           w[SAVE_BANK_FIELD_ITEM_COUNT], vita_room_stock_count(), player_ctrl_cc08(), player_ctrl_cc04(),
                           shop_display_cbfc(), shop_display_cc00(), g_scene1_player_pos[0], g_scene1_player_pos[2],
                           dialog ? dialog->script_group*100+dialog->script_sub : 0,
                           dialog ? dialog->line_idx : -1, display_menu_slide(), display_menu_selected());
        }
#endif
        if (frame == 60)
            boot_event("{\"event\":\"ready\",\"frames\":%u,\"effects\":%u}", frame, effects);
        shared_profile_mark(SHARED_PROFILE_TAIL);
#ifndef VITA_PRESENT_QUEUE
#ifdef VITA_TEST_REPLAY
        if (stamp && !paced) sceKernelDelayThread(65000);
        if (!replay.count || paced)
#endif
            sceDisplayWaitVblankStart();
#else
        /* The vita2d display callback already waits for vblank after each
         * flip, and a full display queue blocks vita2d_swap_buffers().
         * The GPU finish still precedes every pool reset and next draw;
         * split-swap mode enqueues this frame's presentation at its
         * frame_end() (through the display queue's GXM sync objects), while
         * the legacy mode keeps finish -> retire -> swap together. */
#endif
        shared_profile_mark(SHARED_PROFILE_VBLANK);
        shared_profile_frame_end();
#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH
        dungeon_bench_frame(frame);
#endif
    }

#ifdef VITA_TEST_REPLAY
    input_trace_free(&replay);
    input_trace_free(&walk);
#endif
cleanup:
#if defined(VITA_DEFER_VERTS) && VITA_DEFER_VERTS
    /* No deferred vertex job may outlive the frame/GPU resources. */
    vert_jobs_join();
    vert_jobs_shutdown();
#endif
#if defined(VITA_DUNGEON_BENCH) && VITA_DUNGEON_BENCH
    /* Restore the in-memory working record (mode/flags) and drop the save
     * write block as the process exits.  All benchmark save writes were
     * blocked while active; this only returns the RAM state to its snapshot. */
    dungeon_bench_shutdown();
#endif
#if LATE_PRESENT_ENABLED
    /* A loop break can land before the next post-sim completion while the
     * last drawn frame is still outstanding.  Complete its finish -> retire
     * exactly once here (legacy mode also performs its deferred swap), before
     * any cleanup path touches GPU resources. */
    late_present_cleanup();
#endif
#if defined(VITA_FRAME_PIPELINE) && VITA_FRAME_PIPELINE
    /* If pipeline cleanup deferred because a GXM scene is still known
     * open/unknown, no later cleanup may issue sceGxmFinish, unmap or free
     * GPU-visible memory.  Retain resources until process exit. */
    if (frame_pipeline_teardown_deferred()) {
        boot_event_durable("{\"event\":\"frame_pipeline_teardown_deferred\"}");
#ifdef VITA_ASYNC_LOG
        async_log_shutdown();
#endif
        storage_shutdown();
        return result;
    }
#endif
    /* Every loop break can land here before the next iteration's
     * deferred wait: drain once before any cleanup path frees GPU
     * memory or unmaps a texture (baseline is a no-op). */
#if defined(VITA_WIDE_CORNER_HUD) && VITA_WIDE_CORNER_HUD
    /* Close any open corner HUD scope and clear the per-frame arm. */
    vita_wide_corner_hud_frame_end();
#endif
#if defined(VITA_WIDE_WORLD) && VITA_WIDE_WORLD
    /* Restore baseline clip state even if a loop exit lands mid-frame. */
    if (video) vita_wide_world_clip_end();
#endif
#if !LATE_PRESENT_ENABLED
    frame_sync_cleanup(&frame_ops, FRAME_SYNC_DEFER, video ? 1 : 0);
#endif
    shared_profile_shutdown();
#if defined(VITA_GPU_LATE_CUT) && VITA_GPU_LATE_CUT
    {
        const glc_stats *gs = glc_stats_get();
        boot_event_durable("{\"event\":\"gpu_late_cut\",\"schema\":\"gpu_late_cut.v1\","
            "\"ui_triangles_in\":%llu,\"ui_triangles_out\":%llu,"
            "\"ui_strip_draws_in\":%llu,\"ui_strip_draws_out\":%llu,"
            "\"fx_triangles_in\":%llu,\"fx_triangles_out\":%llu,"
            "\"fx_draws_in\":%llu,\"fx_draws_out\":%llu,"
            "\"stage_overlay_skips\":%llu,\"backdrop_prior_skips\":%llu,"
            "\"zero_quads\":%llu}",
            (unsigned long long)gs->ui_triangles_in,
            (unsigned long long)gs->ui_triangles_out,
            (unsigned long long)gs->ui_strip_draws_in,
            (unsigned long long)gs->ui_strip_draws_out,
            (unsigned long long)gs->fx_triangles_in,
            (unsigned long long)gs->fx_triangles_out,
            (unsigned long long)gs->fx_draws_in,
            (unsigned long long)gs->fx_draws_out,
            (unsigned long long)gs->stage_overlay_skips,
            (unsigned long long)gs->backdrop_prior_skips,
            (unsigned long long)gs->zero_quads);
    }
#endif
#ifdef VITA_SIM_COST
    sim_cost_shutdown();
#endif
    attract_stop();
    fade_unload_system_texture();
    scene_town_event_reset();
    scene_buy_reset();
    scene_worldmap_reset();
    audio_trace_close();
    g_ive_se_play_fn = NULL;
    g_music_swap_fn = NULL;
    audio_fade_set_apply_hook(NULL);
    vita_effects_close();
    unload_dungeon();
    scene_map_meshes_reset();
    mesh_tex_cache_reset();
    scene_table_reset();
    scene_walls_reset();
    scene_floor_reset();
    scene_jutan_reset();
    vita_room_drop_actors();
    sysassets_unload_all();
    scene_title_unload_assets();
#if defined(VITA_FAST_PAUSE) && VITA_FAST_PAUSE
    {
        pause_fast_stats pfs;
#if defined(VITA_FAST_PAUSE_PRELOAD) && VITA_FAST_PAUSE_PRELOAD
        scene_pause_preload_shutdown();
#endif
        scene_pause_fast_unload();
        scene_pause_fast_stats(&pfs);
        boot_event_durable("{\"event\":\"pause_fast\",\"calls\":%u,"
                   "\"slot_loads\":%u,\"slot_skips\":%u,"
                   "\"full_loads\":%u,\"warm_calls\":%u,"
                   "\"partial_loads\":%u,\"load_failures\":%u,"
                   "\"invalidations\":%u,\"loaded_mask\":%u,\"variant\":%d}",
                   pfs.calls, pfs.slot_loads, pfs.slot_skips,
                   pfs.full_loads, pfs.warm_calls, pfs.partial_loads,
                   pfs.load_failures, pfs.invalidations,
                   pfs.loaded_mask, pfs.variant);
#if defined(VITA_FAST_PAUSE_PRELOAD) && VITA_FAST_PAUSE_PRELOAD
        {
            pause_preload_stats pps;
            scene_pause_preload_stats(&pps);
            boot_event_durable("{\"event\":\"pause_preload\","
                       "\"start_requests\":%u,\"start_failures\":%u,"
                       "\"completed_requests\":%u,\"cancelled_requests\":%u,"
                       "\"poll_calls\":%u,\"poll_busy_calls\":%u,"
                       "\"decode_calls\":%u,\"decode_failures\":%u,"
                       "\"decode_rejected\":%u,\"decode_bytes\":%u,"
                       "\"done_slots\":%u,\"failed_slots\":%u,"
                       "\"begin_calls\":%u,\"begin_failures\":%u,"
                       "\"copy_calls\":%u,\"copy_failures\":%u,"
                       "\"bytes_copied\":%u,\"finish_calls\":%u,"
                       "\"finish_failures\":%u,\"gpu_aborts\":%u,"
                       "\"peak_stage_bytes\":%u,\"live_stage_bytes\":%u,"
                       "\"done_mask\":%u,\"failed_mask\":%u,"
                       "\"attempted_mask\":%u,\"request_gen\":%u,"
                       "\"request_active\":%u,\"decode_us\":%llu,"
                       "\"begin_us\":%llu,\"copy_us\":%llu,"
                       "\"finish_us\":%llu,\"max_poll_us\":%llu}",
                       pps.start_requests, pps.start_failures,
                       pps.completed_requests, pps.cancelled_requests,
                       pps.poll_calls, pps.poll_busy_calls,
                       pps.decode_calls, pps.decode_failures,
                       pps.decode_rejected, pps.decode_bytes,
                       pps.done_slots, pps.failed_slots,
                       pps.begin_calls, pps.begin_failures,
                       pps.copy_calls, pps.copy_failures,
                       pps.bytes_copied, pps.finish_calls,
                       pps.finish_failures, pps.gpu_aborts,
                       pps.peak_stage_bytes, pps.live_stage_bytes,
                       pps.done_mask, pps.failed_mask,
                       pps.attempted_mask, pps.request_gen,
                       pps.request_active,
                       (unsigned long long)pps.decode_us,
                       (unsigned long long)pps.begin_us,
                       (unsigned long long)pps.copy_us,
                       (unsigned long long)pps.finish_us,
                       (unsigned long long)pps.max_poll_us);
        }
#endif
    }
#endif
#if defined(VITA_MEM_TRACE) && VITA_MEM_TRACE
    mem_trace_prod_shutdown();
#endif
    g_font_alloc_release_cb = NULL;
    for (int i = 0; i < FONT_SLOT_COUNT; ++i)
        font_slot_release(i);
    font_slot_flush_retired();
    font_atlas_free();
#if defined(VITA_SCENE_CACHE) && VITA_SCENE_CACHE
    {
        scene_cache_stats scs;
        vita_quad_cache_stats(&scs);
        boot_event_durable("{\"event\":\"scene_cache\",\"entries\":%u,\"referenced\":%u,"
                   "\"live_owners\":%u,\"retained_bytes\":%llu,"
                   "\"live_bytes\":%llu,\"unreferenced_bytes\":%llu,"
                   "\"max_entries\":%u,\"max_bytes\":%llu,"
                   "\"hits\":%u,\"misses\":%u,\"load_calls\":%u,"
                   "\"load_failures\":%u,\"clone_failures\":%u,"
                   "\"descriptor_clones\":%u,\"descriptor_releases\":%u,"
                   "\"evictions\":%u,\"bypass_capacity\":%u,"
                   "\"bypass_long_name\":%u,\"loaded_bytes\":%llu,"
                   "\"evicted_bytes\":%llu}",
                   scs.entries, scs.referenced_entries, scs.live_owners,
                   (unsigned long long)scs.retained_bytes,
                   (unsigned long long)scs.live_bytes,
                   (unsigned long long)scs.unreferenced_bytes,
                   scs.max_entries, (unsigned long long)scs.max_bytes,
                   scs.hits, scs.misses, scs.load_calls, scs.load_failures,
                   scs.clone_failures, scs.descriptor_clones,
                   scs.descriptor_releases, scs.evictions,
                   scs.bypass_capacity, scs.bypass_long_name,
                   (unsigned long long)scs.loaded_bytes,
                   (unsigned long long)scs.evicted_bytes);
    }
#endif
    if (video) {
        vita_backdrop_free();
        vita_room_shader_finish();
        vita_quad_finish();
        vita2d_fini();
    }
    storage_shutdown();
    if (result == 0)
        boot_event_durable("{\"event\":\"stopped\"}");
#ifdef VITA_ASYNC_LOG
    /* Drain every queued event shared_profile block and join the writer
     * before storage/files/process go away (also reached from goto cleanup
     * early failures; fail_startup may already have shut it down). */
    async_log_shutdown();
#endif
    return result;
}
