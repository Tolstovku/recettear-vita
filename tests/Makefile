# Tests of the engine and of the Vita code that run on a normal computer
# (macOS or Linux, clang or gcc).  From the repository root:
#
#   make -C tests                         build and run everything
#   make -C tests unit                    only the engine's unit tests
#   make -C tests vita                    only the programs in tests/vita
#   make -C tests SAN=-fsanitize=address  with a sanitizer
#
# No game copy is needed.  Tests that read the original files are skipped;
# to run them too, add OPENRECET_GAME_DIR=/path/to/Recettear.
#
# On a computer with an ARM processor, sse2neon.h is needed as for the Vita
# build: SSE2NEON_DIR=/path/to/sse2neon (default: the copy made by build.sh).
# When clang is not the command cc, name it: CC=clang.

CC           ?= cc
SSE2NEON_DIR ?= ../third_party/sse2neon
OPENRECET_GAME_DIR ?=
SAN          ?=
ARCH         ?= $(shell uname -m)
OUT          := build

X86 := $(filter x86_64 amd64,$(ARCH))
ifneq ($(X86),)
override SSE2NEON_DIR := x86
endif

# The include selects the C replacements for x87 code that the Vita uses too.
# -ffp-contract=off is part of the Vita build: float results must not depend
# on fused multiply-add.
CFLAGS  := -std=gnu11 -g -O1 -UNDEBUG -ffp-contract=off -ffunction-sections -fdata-sections \
           -Wall -Wno-unknown-pragmas -Wno-unused -Wno-comment \
           -I../src -I$(SSE2NEON_DIR) -include arm_math.h \
           -DOPENRECET_ROOT=\"$(abspath $(OUT))\" -MMD -MP $(SAN)
# Some test programs contain only a part of the engine; unused functions, and
# what only they call, are left out by the linker.
ifeq ($(shell uname -s),Darwin)
LDFLAGS := -Wl,-dead_strip $(SAN)
else
LDFLAGS := -Wl,--gc-sections $(SAN)
endif

ENGINE_SRCS := \
    ../src/scene1_effects.c ../src/model_anchor.c ../src/bmp.c ../src/tga.c \
    ../src/bmp_lzw.c ../src/lnkdatas_hash.c ../src/lnk_lzss.c ../src/recet_ini.c \
    ../src/input.c ../src/input_trace.c ../src/input_segtrace.c ../src/anchor_trace.c \
    ../src/call_trace.c ../src/rng.c ../src/rng_golden.c ../src/math3d.c \
    ../src/prewindow.c ../src/tick.c ../src/render_quad.c ../src/scene.c \
    ../src/esc_dispatch.c ../src/scene_title.c ../src/scene_buy.c ../src/scene_floor.c \
    ../src/scene_jutan.c ../src/scene_pause.c ../src/scene_walls.c \
    ../src/scene_worldmap.c ../src/scene_guild.c ../src/scene_adv_guild.c \
    ../src/scene_town_event.c ../src/party_roster.c ../src/sim.c ../src/movie.c \
    ../src/music.c ../src/audio.c ../src/audio_mci.c ../src/audio_fade.c \
    ../src/audio_se_names.c ../src/save_bank.c ../src/save_io.c ../src/save_work.c \
    ../src/save_picker.c ../src/encyclopedia.c ../src/item_use.c ../src/dungeon_results.c \
    ../src/title_continue_picker.c ../src/settings.c ../src/customer_hearts.c ../src/sysassets.c \
    ../src/nowloading.c ../src/worker_load.c ../src/state_va.c ../src/fade.c \
    ../src/font.c ../src/font_atlas.c ../src/font_alloc.c ../src/font_upload.c \
    ../src/tables_buysell.c ../src/tables_chara.c ../src/tables_config.c \
    ../src/tables_enemy.c ../src/tables_enemylist.c ../src/tables_event.c \
    ../src/tables_gousei.c ../src/tables_item.c ../src/tables_kyaku.c \
    ../src/tables_news.c ../src/tables_oder.c ../src/tables_model.c ../src/tables_snews.c \
    ../src/tables_stage.c ../src/tables_tuto.c ../src/customer_haggle.c \
    ../src/customer_roster.c ../src/customer_seller.c ../src/news_daily.c \
    ../src/event_probe.c ../src/customer_dialogue.c ../src/dialogue_macros.c \
    ../src/customer_service.c ../src/xfile.c ../src/mesh.c ../src/mesh_load.c \
    ../src/mesh_draw.c ../src/scene_table.c ../src/scene_map_meshes.c ../src/scene_sc1.c \
    ../src/stage_state.c ../src/stage_palette.c ../src/scene1_records.c \
    ../src/scene1_spawn.c ../src/scene1_particles_tick.c ../src/scene1_records_c_tick.c \
    ../src/scene1_records_c_spawn.c ../src/scene1_records_b_spawn.c \
    ../src/scene1_records_b_tick.c ../src/scene1_combat_sm.c ../src/scene1_overlay.c \
    ../src/scene1_overlay_helpers.c ../src/scene1_overlay_table.c \
    ../src/scene1_dungeon_clear_banner.c ../src/scene1_fx_overlays.c \
    ../src/scene1_postload.c ../src/scene1_preload.c ../src/scene1_sim.c \
    ../src/scene1_camera.c ../src/floor_layout.c ../src/actor_spawn.c \
    ../src/scene1_per_frame_open.c ../src/scene1_shop_walker_helpers.c \
    ../src/story_visitor.c ../src/scene1_walker_pass_init.c ../src/scene1_maplight.c \
    ../src/scene1_wide_followup_helpers.c ../src/stage_load_pulse.c \
    ../src/debug_param_tick.c ../src/title_save_dialog.c ../src/scene_new_game.c \
    ../src/stage_gate.c ../src/xp_curve.c ../src/stage_post_load.c ../src/d3d_pool.c \
    ../src/d3d_tex_names.c ../src/mem_probe.c ../src/chara_equip.c ../src/chara_skills.c \
    ../src/guild_stock.c ../src/retail_image.c ../src/guild_fusion.c ../src/scene1_hud.c \
    ../src/scene1_top_hud.c ../src/chr_sprite_meta.c ../src/scene1_chr_sprite.c \
    ../src/scene1_chr_walker.c ../src/scene1_chr_prepass.c ../src/scene1_chr_shadow.c \
    ../src/scene1_render.c ../src/scene1_bg_npc.c ../src/scene1_player_ctrl.c \
    ../src/scene1_shop_display.c ../src/scene1_display_menu.c \
    ../src/scene1_counter_menu.c ../src/scene1_companion_ctrl.c \
    ../src/scene1_conversation_pose.c ../src/scene1_intro_dialogue.c \
    ../src/scene1_tutorial_dispatch.c ../src/scene1_day_close.c ../src/scene1_actor_say.c \
    ../src/speech_bubble.c ../src/scene_day_end.c ../src/scene_gameover.c \
    ../src/skip_event.c ../src/choice_box.c ../src/scene1_dialogue.c \
    ../src/scene1_dialogue_run.c ../src/collision_mesh.c ../src/collision_query.c \
    ../src/collision_resolve.c ../src/collision_house.c ../src/map_collision.c \
    ../src/actor_table.c ../src/enemy_place.c ../src/party.c ../src/dungeon_objects.c \
    ../src/dungeon_flow.c ../src/dungeon_party.c ../src/party_move.c ../src/actor_ai.c \
    ../src/record_hit.c ../src/table_c.c ../src/sha256.c ../src/se_pack.c
UNIT_SRCS := \
    test_main.c test_bmp.c test_tga.c test_bmp_lzw.c test_lnkdatas_hash.c test_lnk_lzss.c \
    test_recet_ini.c test_input_poll.c test_input_trace.c test_input_segtrace.c \
    test_anchor_trace.c test_rng.c test_rng_golden.c test_math3d.c test_prewindow.c \
    test_tick.c test_render_quad.c test_scene.c test_esc_dispatch.c test_scene_title.c \
    test_scene_title_sim.c test_scene_title_settings.c test_scene_buy.c \
    test_scene_floor.c test_scene_jutan.c test_scene_pause.c test_encyclopedia.c \
    test_scene_walls.c test_scene_worldmap.c test_sim.c test_music.c test_audio.c \
    test_audio_mci.c test_audio_fade.c test_audio_trace.c test_audio_se_table.c \
    test_save_bank.c test_save_io.c test_save_work.c test_title_continue_picker.c \
    test_settings.c test_sysassets.c test_nowloading.c test_worker_load.c test_state_va.c \
    test_fade.c test_font.c test_font_atlas.c test_font_alloc.c test_font_upload.c \
    test_tables_buysell.c test_tables_chara.c test_tables_config.c test_tables_enemy.c \
    test_tables_enemylist.c test_tables_event.c test_tables_gousei.c test_tables_item.c \
    test_tables_kyaku.c test_tables_news.c test_tables_oder.c test_tables_model.c \
    test_tables_snews.c test_tables_stage.c test_tables_tuto.c test_customer_haggle.c \
    test_customer_roster.c test_news_daily.c test_customer_dialogue.c \
    test_dialogue_macros.c test_customer_service.c test_xfile.c test_mesh.c \
    test_mesh_load.c test_mesh_draw.c test_scene_table.c test_scene_map_meshes.c \
    test_scene_sc1.c test_stage_state.c test_stage_palette.c test_story_visitor.c \
    test_scene1_spawn.c test_scene1_particles_tick.c test_scene1_postload.c \
    test_scene1_preload.c test_scene1_sim.c test_scene1_records_c_tick.c \
    test_scene1_records_c_spawn.c test_scene1_records_b_spawn.c \
    test_scene1_records_b_tick.c test_scene1_combat_sm.c test_scene1_overlay.c \
    test_scene1_overlay_table.c test_scene1_camera.c test_scene1_shop_walker.c \
    test_scene1_customer_npc.c test_scene1_per_frame_open.c \
    test_scene1_walker_pass_init.c test_scene1_shop_display.c test_scene1_display_menu.c \
    test_scene1_counter_menu.c test_scene1_day_close.c test_scene1_maplight.c \
    test_scene1_wide_followup_helpers.c test_scene1_dungeon_clear_banner.c \
    test_scene1_fx_overlays.c test_stage_load_pulse.c test_debug_param_tick.c \
    test_title_save_dialog.c test_scene_new_game.c test_stage_gate.c test_floor_layout.c \
    test_map_collision.c test_actor_table.c test_xp_curve.c test_stage_post_load.c \
    test_d3d_pool.c test_d3d_tex_names.c test_chara_equip.c test_chara_skills.c \
    test_guild_stock.c test_scene1_hud.c test_chr_sprite_meta.c test_scene1_chr_sprite.c \
    test_scene1_chr_walker.c test_scene1_chr_prepass.c test_scene1_chr_shadow.c \
    test_scene1_render.c test_scene1_bg_npc.c test_scene1_player_ctrl.c \
    test_scene1_conversation_pose.c test_collision_mesh.c test_collision_query.c \
    test_collision_resolve.c test_se_pack.c test_scene1_dialogue.c \
    test_scene1_dialogue_run.c test_skip_event.c test_choice_box.c test_scene_adv_guild.c \
    test_scene_town_event.c

ENGINE_OBJS := $(addprefix $(OUT)/,$(notdir $(ENGINE_SRCS:.c=.o)))
UNIT_OBJS   := $(addprefix $(OUT)/,$(UNIT_SRCS:.c=.o))

.PHONY: all unit vita game clean
all: unit vita

unit: $(OUT)/run_tests game
	./$(OUT)/run_tests

$(OUT)/run_tests: $(ENGINE_OBJS) $(UNIT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ -lm

# These two are compiled as on the Vita (portable replacements for inline
# assembly and Windows calls).
$(OUT)/math3d.o $(OUT)/model_anchor.o $(OUT)/scene1_effects.o: CFLAGS += -DVITA_MATH_UNIT -Ivita/shims

$(OUT)/%.o: ../src/%.c | $(OUT)
	$(CC) $(CFLAGS) -c -o $@ $<

$(OUT)/%.o: %.c | $(OUT)
	$(CC) $(CFLAGS) -c -o $@ $<

# ---- tests/vita -----------------------------------------------------------
# These play whole menus and dungeon steps with the engine.  Some include an
# engine file to reach its static functions; "without" then names the object
# that the test replaces.

VITA_SCENARIOS := purchase departure results destinations orb particle_spawn \
    new_game_save resume_inventory merchant furniture stairs combat
$(OUT)/purchase:         without := scene_guild scene1_display_menu
$(OUT)/departure:        without := scene_adv_guild
$(OUT)/results:          without := scene1_sim
$(OUT)/destinations:     without := scene_worldmap
$(OUT)/resume_inventory: without := scene
$(OUT)/merchant:         without := customer_service scene_guild scene1_shop_display
$(OUT)/stairs:           without := scene1_sim worker_load
$(OUT)/combat:           without := dungeon_party
$(OUT)/purchase: vita/stock_row.c
$(OUT)/merchant: vita/vending.c vita/shelf.c
# The deferred load of the Vita build.
$(OUT)/vita_worker.o: ../src/worker_load.c | $(OUT)
	$(CC) $(CFLAGS) -DVITA_MATH_UNIT -Ivita/shims -c -o $@ $<
$(OUT)/stairs: $(OUT)/vita_worker.o
$(addprefix $(OUT)/,$(VITA_SCENARIOS)): $(OUT)/%: vita/%.c $(ENGINE_OBJS) vita/game_file.h vita/transition.h
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) $(LDFLAGS) -Ivita -o $@ $(filter %.c,$^) \
	    $(filter-out $(patsubst %,$(OUT)/%.o,$(without)),$(filter %.o,$^)) -lm

# These check single files with the options of the Vita build.
VITA_MODULES := near_jobs plan_batch vert_jobs pixel_oracle fillcut_core phase_align \
    level_abilities movie talk_pictures
# This one needs a long double of 64 bits, as on the Vita (macOS on ARM).
ifeq ($(shell uname -s)$(X86),Darwin)
VITA_MODULES += mapcol
endif
MODULE = $(CC) $(filter-out -MMD -MP -include arm_math.h,$(CFLAGS)) -O2 -I../src/vita $(LDFLAGS) \
    -o $@ $(patsubst %,-D%=1,$(options)) $(filter %.c %.o,$^) -lm -lpthread
HALL := VITA_FAST_HALL VITA_LIGHT_SPLIT VITA_LIGHT_GEOM VITA_SURFACE_REUSE VITA_FAST_OPAQUE \
    VITA_OBJECT_GPU VITA_DEFER_VERTS VITA_NEAR_JOBS

$(OUT)/near_jobs:   options := $(HALL) VITA_GPU_TRANSFORM
$(OUT)/near_jobs:   vita/near_jobs.c
$(OUT)/plan_batch:  options := VITA_NEAR_JOBS VITA_STAGE_BATCH VITA_NEAR_SUBMIT_TRIM VITA_BATCH_INDEX_TRIM \
                               $(if $(X86),,VITA_PREP_NEON)
$(OUT)/plan_batch:  vita/plan_batch.c
$(OUT)/vert_jobs:   options := $(HALL) VITA_FRAME_PIPELINE VITA_STAGE_BATCH VITA_STAGE_FAST VITA_MODEL_FAST \
                               VITA_VJ_TWO_WORKERS VERT_JOBS_HOST_TEST
$(OUT)/vert_jobs:   vita/vert_jobs.c ../src/vita/vert_jobs.c
$(OUT)/pixel_oracle $(OUT)/fillcut_core: options := VITA_FILL_CUT
$(OUT)/pixel_oracle: vita/pixel_oracle.c ../src/vita/fillcut.c
$(OUT)/fillcut_core: vita/fillcut_core.c ../src/vita/fillcut.c ../src/bmp.c
$(OUT)/phase_align: options := VITA_TIMING_ADAPTER VITA_PHASE_ALIGN
$(OUT)/phase_align: vita/phase_align.c ../src/vita/timing_adapter.c ../src/tick.c \
                    ../src/call_trace.c ../src/rng.c
$(OUT)/level_abilities: vita/level_abilities.c ../src/level_abilities.c
$(OUT)/talk_pictures: private CFLAGS += -D__vita__ -Ivita/shims
$(OUT)/talk_pictures: options := VITA_PORTRAIT_FAST
$(OUT)/talk_pictures: vita/talk_pictures.c ../src/story_pictures.c ../src/scene_buy.c
$(OUT)/movie: vita/movie.c vita/movie/turbojpeg.h
$(OUT)/movie: private CFLAGS += -Ivita/movie
# The plain and the fast version of map_collision.c in one program.
$(OUT)/mapcol: $(wildcard vita/mapcol/*.c) $(OUT)/mapcol_old.o $(OUT)/mapcol_new.o
$(addprefix $(OUT)/,$(VITA_MODULES)): $(wildcard ../src/vita/*.h) | $(OUT)
	$(MODULE)

mapcol_names := mapcol_ground mapcol_ray mapcol_load_x mapcol_clear_all mapcol_maptype \
    g_mapcol_slot g_mapcol_objs g_mapcol_movers g_mapcol_wall_pass
$(OUT)/mapcol_old.o $(OUT)/mapcol_new.o: $(OUT)/mapcol_%.o: ../src/map_collision.c | $(OUT)
	$(CC) $(CFLAGS) -O2 $(foreach n,$(mapcol_names),-D$(n)=$*_$(n)) $(options) -c -o $@ $<
$(OUT)/mapcol_new.o: options := -DVITA_MAPCOL_INDEX=1 -DVITA_MAPCOL_SKIP_ZERO_ROT=1 -DVITA_MAPCOL_FAST=1

vita: $(addprefix $(OUT)/,$(VITA_SCENARIOS) $(VITA_MODULES)) game
	@set -e; for t in $(VITA_SCENARIOS) $(VITA_MODULES); do echo "== $$t"; ./$(OUT)/$$t; done

# ---- files of the original game -------------------------------------------

game: | $(OUT)
ifneq ($(OPENRECET_GAME_DIR),)
	python3 game_files.py "$(OPENRECET_GAME_DIR)" $(OUT)
endif

$(OUT):
	@mkdir -p $@

clean:
	rm -rf $(OUT)

-include $(ENGINE_OBJS:.o=.d) $(UNIT_OBJS:.o=.d)
