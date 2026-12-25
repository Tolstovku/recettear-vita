# Recettear-Vita, the PS Vita port of OpenRecet.
#
#   cmake -S src/vita -B build -DSSE2NEON_DIR=/path/to/sse2neon
#   cmake --build build
#
# With no other options this gives the normal player build.  The result is
# build/Recettear-Vita.vpk.  VITASDK must be set in the environment.
cmake_minimum_required(VERSION 3.19)
if(NOT DEFINED ENV{VITASDK})
    message(FATAL_ERROR "Set the VITASDK environment variable to your VitaSDK folder")
endif()
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake")
endif()
project(recettear_vita C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(SSE2NEON_DIR "" CACHE PATH "Directory containing sse2neon.h (v1.9.1)")
if(NOT EXISTS "${SSE2NEON_DIR}/sse2neon.h")
    message(FATAL_ERROR "Set SSE2NEON_DIR to the sse2neon v1.9.1 checkout")
endif()
set(OPENRECET_ART_DIR "" CACHE PATH
    "Folder that contains sce_sys/ with the bubble pictures; empty = no pictures")

# ---- program --------------------------------------------------------------

set(T Recettear-Vita)
file(GLOB engine CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../*.c")
# These engine files are for the Windows build only.
list(FILTER engine EXCLUDE REGEX "/(main|sprite|layers|msgbox_hook|d3d_trace)\\.c$")
add_executable(${T} main.c attract.c backdrop.c effects.c input_vita.c quad.c
    room.c gxm_guard.c shared_profile.c ${engine})
target_include_directories(${T} PRIVATE ..)
target_include_directories(${T} SYSTEM PRIVATE "${SSE2NEON_DIR}")
target_compile_features(${T} PRIVATE c_std_11)
# -ffp-contract=off: no fused multiply-add, so the game's float results stay
# the same as in the reference engine.
target_compile_options(${T} PRIVATE -O2 -fno-strict-aliasing
    -ffunction-sections -fdata-sections -ffp-contract=off)
target_link_options(${T} PRIVATE -Wl,-q -Wl,--gc-sections
    -Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/module-space.ld)
set_property(TARGET ${T} APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/module-space.ld")
target_link_libraries(${T} PRIVATE
    SDL2 vita2d freetype png turbojpeg jpeg z m SceGxm_stub SceDisplay_stub SceCtrl_stub
    SceAppMgr_stub SceAppUtil_stub SceAudio_stub SceAudioIn_stub SceSysmodule_stub SceIofilemgr_stub
    SceCommonDialog_stub SceTouch_stub SceHid_stub SceMotion_stub ScePower_stub SceProcessmgr_stub
    ScePgf_stub ScePvf_stub SceKernelDmacMgr_stub SceLibKernel_stub
)

# Send calls of a library function through __wrap_<name> in our own sources.
function(wrap_calls)
    foreach(name IN LISTS ARGN)
        target_link_options(${T} PRIVATE -Wl,--wrap=${name})
    endforeach()
endfunction()
wrap_calls(sceGxmBeginScene sceGxmEndScene
    sceGxmReserveVertexDefaultUniformBuffer sceGxmReserveFragmentDefaultUniformBuffer)

# player_option(NAME "text" [NEEDS other...] [SOURCES file...])
# An option of the normal build, ON by default.  It defines NAME=1 and adds its
# sources.  Turning one OFF selects the plain code path; options that need it
# are then left out too.  Every option here is meant to leave the game's rules
# unchanged unless its text says otherwise.
#
# dev_option(...) is the same for test programs: OFF by default, and it is an
# error to turn one on without the options it needs.
function(add_option name)
    cmake_parse_arguments(A "" "" "NEEDS;SOURCES" ${ARGN})
    foreach(n IN LISTS A_NEEDS)
        if(NOT USE_${n})
            if(name IN_LIST dev_names)
                message(FATAL_ERROR "${name} needs ${n}=ON")
            endif()
            message(STATUS "${name} left out: it needs ${n}")
            set(USE_${name} OFF PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(USE_${name} ON PARENT_SCOPE)
    target_compile_definitions(${T} PRIVATE ${name}=1)
    if(A_SOURCES)
        target_sources(${T} PRIVATE ${A_SOURCES})
    endif()
endfunction()
macro(player_option name text)
    option(${name} "${text}" ON)
    set(USE_${name} OFF)
    if(${name})
        add_option(${name} ${ARGN})
    endif()
endmacro()
macro(dev_option name text)
    option(${name} "${text}" OFF)
    list(APPEND dev_names ${name})
    set(USE_${name} OFF)
    if(${name})
        add_option(${name} ${ARGN})
    endif()
endmacro()

# Recorded input is replayed one step per picture, so the display queue must
# not set the pace.
if(VITA_TEST_REPLAY)
    set(VITA_PRESENT_QUEUE OFF)
endif()

# ---- sound, log and files -------------------------------------------------

player_option(VITA_ASYNC_LOG "Write startup.jsonl from a low-priority thread" SOURCES async_log.c)
player_option(VITA_ASYNC_VOICE "Read and decode voice clips on a low-priority thread")
player_option(VITA_ASYNC_MUSIC "Read music on its own thread")
player_option(VITA_SE_PREDECODE "Decode sound effects in the background before first use (8 MiB)")
player_option(VITA_SE_MONO_CACHE "Keep mono sound effects as mono (half the memory)" NEEDS VITA_SE_PREDECODE)
player_option(VITA_TGA_DIRECT_DECODE "Decode bottom-up TGA rows in place")

# ---- frame pacing and the two-frame pipeline ------------------------------

# Finish the GPU work and swap the picture together, after the next step.
player_option(VITA_LATE_PRESENT "Wait for the GPU and swap the picture after the next game step" SOURCES late_present.c)
player_option(VITA_QUAD_BATCH "Join neighbouring 2D quads into one draw")
if(USE_VITA_QUAD_BATCH)
    # A waiting batch must be drawn before anybody changes the GPU state.
    target_sources(${T} PRIVATE gxm_draw_hook.c)
    wrap_calls(sceGxmDraw sceGxmSetVertexStream sceGxmSetVertexProgram sceGxmSetFragmentProgram
        sceGxmSetFragmentTexture sceGxmSetCullMode sceGxmSetFrontDepthFunc sceGxmSetBackDepthFunc
        sceGxmSetFrontDepthWriteEnable sceGxmSetBackDepthWriteEnable sceGxmSetUniformDataF)
endif()
# Textures of a scene are counted and kept while somebody uses them.
player_option(VITA_SCENE_CACHE "Keep shared scene textures loaded" SOURCES scene_cache.c)
# The game always runs 60 steps a second; pictures come as fast as they can.
player_option(VITA_TIMING_ADAPTER "60 game steps a second at any picture rate" SOURCES timing_adapter.c)
player_option(VITA_PHASE_ALIGN "One game step per picture at 60 pictures a second" NEEDS VITA_TIMING_ADAPTER)
player_option(VITA_PRESENT_QUEUE "Pace by the display queue alone" NEEDS VITA_TIMING_ADAPTER)

# ---- room geometry --------------------------------------------------------

player_option(VITA_SURFACE_REUSE "Reuse the lit colours of unchanged surfaces")
player_option(VITA_GPU_TRANSFORM "Position and fog of reused surfaces on the GPU" NEEDS VITA_SURFACE_REUSE)
player_option(VITA_REUSE_HOUSE "Reuse lit colours in the shop" NEEDS VITA_SURFACE_REUSE)
if(USE_VITA_REUSE_HOUSE)
    target_compile_definitions(${T} PRIVATE SURFACE_REUSE_ENTRIES=512)
endif()
player_option(VITA_FAST_HALL "Reuse lit colours of every dungeon floor surface" NEEDS VITA_SURFACE_REUSE)
player_option(VITA_FAST_HALL_OVERLAY "The same for the translucent stage passes" NEEDS VITA_FAST_HALL)
player_option(VITA_FAST_OPAQUE "GPU transform where a cached box proves that nothing is cut" NEEDS VITA_FAST_HALL)
player_option(VITA_DUNGEON_GROUP_CULL "Skip dungeon mesh groups that are outside the view")
player_option(VITA_OPAQUE_HSR "Draw surfaces proven opaque without blending or discard")
player_option(VITA_INLINE_CLAMP "Inline min/max per vertex")
player_option(VITA_PREP_NEON "NEON code for vertex preparation")
player_option(VITA_LIGHT_SPLIT "Cache light direction and light colour apart" NEEDS VITA_FAST_HALL)
player_option(VITA_LIGHT_GEOM "Cache the part of lighting that no light changes" NEEDS VITA_FAST_HALL VITA_LIGHT_SPLIT)
player_option(VITA_OBJECT_GPU "Cached lighting and GPU transform for static objects" NEEDS VITA_FAST_OPAQUE VITA_FAST_HALL VITA_LIGHT_GEOM)
player_option(VITA_STAGE_FAST "Avoid repeated CPU work for stage and objects")
player_option(VITA_PERSISTENT_GEOMETRY "Keep floor meshes in GPU-mapped memory")
player_option(VITA_SHOP_TRANSFORM_CACHE "Remember the shop's world matrices")
player_option(VITA_NODISCARD_BLEND "No discard for blended draws that write no depth")
player_option(VITA_STAGE_BATCH "Join neighbouring stage draws with the same state")
player_option(VITA_BATCH_INDEX_TRIM "Do not copy the indices of a batch of one draw" NEEDS VITA_STAGE_BATCH)
player_option(VITA_NEAR_SUBMIT_TRIM "Four vertices instead of six for a clipped quad")
player_option(VITA_BLEND_BATCH "Join neighbouring effect strips with the same state" NEEDS VITA_QUAD_BATCH)
player_option(VITA_BLEND_BATCH_LATE "Do not end a batch for a state change that changes nothing" NEEDS VITA_BLEND_BATCH)

# Prepare the next picture's room while the GPU still draws the last one.
player_option(VITA_PREP_OVERLAP "Prepare the shop room during the GPU wait" NEEDS VITA_LATE_PRESENT
    SOURCES prep_overlap.c prep_overlap_gxm.c)
player_option(VITA_HALL_PREP "The same for dungeon floors" NEEDS VITA_PREP_OVERLAP)
player_option(VITA_PREP_PERSIST "Use the mapped floor meshes there" NEEDS VITA_PERSISTENT_GEOMETRY VITA_HALL_PREP)
player_option(VITA_PREP_STREAM_SHARE "Share equal colour streams there" NEEDS VITA_PREP_OVERLAP)

# ---- game step ------------------------------------------------------------

player_option(VITA_MAPCOL_SKIP_ZERO_ROT "Skip a turn by zero in floor queries")
player_option(VITA_MAPCOL_INDEX "Index map collision triangles by place")
player_option(VITA_MAPCOL_FAST "Faster floor and wall queries, same answers" NEEDS VITA_MAPCOL_INDEX)
player_option(VITA_OVERLAY_ACTIVE_SET "List the used overlay slots")
player_option(VITA_PARTY_RAYDIR_TABLE "Table of ray directions for the party")
player_option(VITA_SHOP_CUSTOMER_RAYDIR_TABLE "Table of walk directions for customers")
player_option(VITA_TICKSUB_PARTICLE_IDLE_SKIP "Visit only the used particle slots")
player_option(VITA_TICKSUB_OVERLAY_ACTIVE_MASK "Visit only the used overlay slots")
player_option(VITA_TICKSUB_ACTOR_SAY_LAZY_TEXT "Build speech bubble text only when a bubble opens")

# ---- wide picture ---------------------------------------------------------

# The original picture is 4:3.  These options fill the 16:9 screen in the shop
# and in dungeons.  Menus and scenes with a painted background stay 4:3.
player_option(VITA_WIDE_WORLD "Wide picture in the shop and in dungeons" SOURCES wide_world.c)
player_option(VITA_WIDE_CORNER_HUD "Move the corner displays outwards on a wide picture" NEEDS VITA_WIDE_WORLD
    SOURCES wide_corner_hud.c)
player_option(VITA_WIDE_SERVICE "Stay wide while customers are served" NEEDS VITA_WIDE_WORLD)
player_option(VITA_WIDE_STORY "Stay wide in story scenes over the shop room" NEEDS VITA_WIDE_SERVICE)

# ---- pause menu -----------------------------------------------------------

player_option(VITA_FAST_PAUSE "Load the pause pictures once and keep them" SOURCES fast_pause.c)
player_option(VITA_FAST_PAUSE_PRELOAD "Decode the pause pictures in the background" NEEDS VITA_FAST_PAUSE VITA_LATE_PRESENT
    SOURCES pause_preload.c)
# libvita2d leaves two owner fields of an empty texture unset.  Set them, so
# that freeing the texture cannot free somebody else's memory.
player_option(VITA_CLEAR_TEXTURE_OWNERS "Clear unset owner fields of empty textures")
player_option(VITA_PAUSE_EARLY "Start preparing the pause pictures at the title"
    NEEDS VITA_FAST_PAUSE_PRELOAD VITA_CLEAR_TEXTURE_OWNERS SOURCES pause_early.c)

# ---- controls -------------------------------------------------------------

player_option(VITA_START_NO_TITLE_QUIT "Start does not close the game at the title")
player_option(VITA_INPUT_FRAME_LATCH "Read the buttons every picture and lose no press" NEEDS VITA_TIMING_ADAPTER)
player_option(VITA_INPUT_FAIL_RELEASE "Release held buttons when the controls cannot be read")
player_option(VITA_SHOP_CAMERA "Triangle changes the shop camera")

# ---- two pictures in flight and worker threads ----------------------------

# The CPU prepares picture N while the GPU draws picture N-1.
player_option(VITA_FRAME_PIPELINE "Two pictures in flight" NEEDS VITA_LATE_PRESENT VITA_PREP_OVERLAP VITA_PRESENT_QUEUE
    SOURCES frame_pipeline.c frame_pipeline_pool.c)
if(USE_VITA_FRAME_PIPELINE)
    wrap_calls(vita2d_pool_malloc vita2d_pool_memalign vita2d_pool_free_space vita2d_pool_reset)
endif()
player_option(VITA_POOL_ROOM "More vertex memory for boss floors" NEEDS VITA_FRAME_PIPELINE)
player_option(VITA_WOBBLE_DIRECT "Draw the screen wobble without an extra target" NEEDS VITA_FRAME_PIPELINE)
player_option(VITA_RISE_FADE_FIX "Never skip the first picture of the floor cross-fade")
player_option(VITA_DEFER_VERTS "Prepare vertices on a worker thread" NEEDS VITA_FRAME_PIPELINE VITA_FAST_HALL VITA_STAGE_BATCH
    SOURCES vert_jobs.c)
player_option(VITA_VJ_TWO_WORKERS "Two worker threads" NEEDS VITA_DEFER_VERTS)
player_option(VITA_MODEL_FAST "3D models on the worker threads" NEEDS VITA_DEFER_VERTS)
player_option(VITA_NEAR_JOBS "Cut surfaces at the near plane on the worker threads"
    NEEDS VITA_DEFER_VERTS VITA_OBJECT_GPU VITA_FAST_HALL VITA_GPU_TRANSFORM)
player_option(VITA_NEAR_FAST "Prepare each corner of a cut triangle once"
    NEEDS VITA_NEAR_JOBS VITA_STAGE_BATCH VITA_NEAR_SUBMIT_TRIM VITA_STAGE_FAST)

# ---- models, effects and pixels -------------------------------------------

player_option(VITA_ANCHOR_FAST "Faster model poses, same result")
player_option(VITA_ANCHOR_PRELOAD "Load model animation with the floor")
player_option(VITA_GPU_LATE_CUT "Leave out draws that cannot change a pixel" SOURCES gpu_late_cut.c)
player_option(VITA_FILL_CUT "Cheaper pixels for blended layers" NEEDS VITA_NODISCARD_BLEND VITA_OPAQUE_HSR VITA_GPU_LATE_CUT
    SOURCES fillcut.c)
player_option(VITA_FONT_ADJACENT_BATCH "Join neighbouring letters of the same texture")
player_option(VITA_ACTOR_FAST "Less CPU work per sprite and shadow" SOURCES actor_fast.c)
player_option(VITA_POST_FAST "List the live effects once per picture")
player_option(VITA_STEP_FAST "Skip wall checks that are proven to miss" SOURCES step_fast.c)
player_option(VITA_SHOP_FAST "Draw shop and town through the dungeon paths"
    NEEDS VITA_REUSE_HOUSE VITA_PREP_PERSIST VITA_DEFER_VERTS VITA_PREP_STREAM_SHARE VITA_FAST_HALL VITA_FAST_OPAQUE VITA_NEAR_JOBS)
player_option(VITA_PORTRAIT_FAST "Draw portraits from graphics memory" NEEDS VITA_FRAME_PIPELINE VITA_SCENE_CACHE
    SOURCES portrait_fast.c)
# Leaves graphics memory free; without room the normal place is used.
player_option(VITA_PAUSE_PHYCONT "Pause pictures in contiguous main memory" NEEDS VITA_PAUSE_EARLY
    SOURCES pause_phycont.c)

# ---- developer builds -----------------------------------------------------
# For measuring and testing only.  All OFF in the player build.

# Times of the parts of a picture.
dev_option(VITA_PERF_TEXT "Show the time of each part of a picture on the screen")
dev_option(VITA_FPS_PROFILE "Room draw counters, one log line per 120 pictures")
dev_option(VITA_SHARED_PROFILE "Record times of every picture (shared_profile.h)")
if(USE_VITA_SHARED_PROFILE)
    wrap_calls(vita2d_wait_rendering_done)
endif()
dev_option(VITA_SIM_COST "Record the time of each part of a game step" SOURCES sim_cost.c sim_cost_wrap.c)
if(USE_VITA_SIM_COST)
    wrap_calls(sim_step_a scene1_ingame_tick scene1_particles_tick scene1_records_b_tick table_c_tick
        actor_pass actor_bone_timers_tick scene1_player_ctrl_tick dungeon_player_tick party_tick
        actor_say_tick dungeon_event_tick scene1_tutorial_dispatch_tick scene1_intro_dialogue_tick
        scene1_intro_dialogue_fade_kick dobj_tick trap_spots_tick dungeon_fall_tick
        worker_load_run_deferred music_step_default speech_bubble_tick dungeon_title_banner_tick
        party_got_item_tick title_save_dialog_anim_tick scene1_hud_slide_tick
        scene1_top_hud_shake_tick scene1_top_hud_tooltip_off scene1_top_hud_xp_tick
        scene1_top_hud_money_tick scene1_top_hud_worldmap_tooltip_tick
        scene1_top_hud_house_tooltip_tick audio_play_se_by_id audio_play_se_file input_vita_poll
        mapcol_ground mapcol_ray)
endif()
dev_option(VITA_MEM_TRACE "Log free memory and its low points" SOURCES mem_trace.c)

# The benchmark walks through dungeon floors by itself.  It writes no saves.
dev_option(VITA_DUNGEON_BENCH "Automatic benchmark of dungeon floors" SOURCES dungeon_bench.c)
dev_option(VITA_BENCH_BOSS "Add the boss floors" NEEDS VITA_DUNGEON_BENCH)
dev_option(VITA_BENCH_SPECIAL "Add Lapis Ruins 30F and the Boss Rush floors" NEEDS VITA_BENCH_BOSS)
dev_option(VITA_BENCH_HALL "Measure the Hall of Trials instead" NEEDS VITA_DUNGEON_BENCH)
dev_option(VITA_BENCH_SHOP "Measure the shop instead" NEEDS VITA_DUNGEON_BENCH)
# Switches the wait for the screen off for a while; the picture tears.
dev_option(VITA_DUNGEON_CAPACITY "Also measure each floor without the 60 FPS limit"
    NEEDS VITA_DUNGEON_BENCH VITA_PRESENT_QUEUE VITA_PHASE_ALIGN VITA_INPUT_FRAME_LATCH)
dev_option(VITA_DUNGEON_TOUR "Visit five dungeon floors, 30 seconds each, with normal controls"
    NEEDS VITA_DUNGEON_BENCH SOURCES dungeon_tour.c)
if(USE_VITA_DUNGEON_TOUR AND USE_VITA_DUNGEON_CAPACITY)
    message(FATAL_ERROR "VITA_DUNGEON_TOUR and VITA_DUNGEON_CAPACITY cannot be used together")
endif()
dev_option(VITA_TEST_REPLAY "Read the buttons from a recorded file")

# ---- package --------------------------------------------------------------

if(OPENRECET_ART_DIR)
    get_filename_component(art_dir "${OPENRECET_ART_DIR}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
    if(NOT EXISTS "${art_dir}/sce_sys/icon0.png")
        message(FATAL_ERROR "OPENRECET_ART_DIR=${art_dir} has no sce_sys/icon0.png")
    endif()
endif()
# The pictures are copied into the build folder and named with relative paths:
# FILE of vita_create_vpk() breaks when the path of this folder has a space.
file(REMOVE_RECURSE "${CMAKE_CURRENT_BINARY_DIR}/art")
configure_file(LICENSES.txt "${CMAKE_CURRENT_BINARY_DIR}/LICENSES.txt" COPYONLY)
set(pack_flags " -a LICENSES.txt=LICENSES.txt")
set(art "${CMAKE_CURRENT_BINARY_DIR}/LICENSES.txt")
if(OPENRECET_ART_DIR)
    file(GLOB_RECURSE pictures CONFIGURE_DEPENDS RELATIVE "${art_dir}"
        "${art_dir}/sce_sys/*.png" "${art_dir}/sce_sys/*.xml")
    foreach(f IN LISTS pictures)
        configure_file("${art_dir}/${f}" "${CMAKE_CURRENT_BINARY_DIR}/art/${f}" COPYONLY)
        string(APPEND pack_flags " -a art/${f}=${f}")
        list(APPEND art "${CMAKE_CURRENT_BINARY_DIR}/art/${f}")
    endforeach()
endif()
set(VITA_PACK_VPK_FLAGS "${pack_flags}" CACHE STRING "vita-pack-vpk flags" FORCE)
vita_create_self(eboot.bin ${T})
vita_create_vpk(${T}.vpk VSBT00001 eboot.bin VERSION "01.00" NAME "Recettear")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${T}.vpk.out" APPEND DEPENDS ${art})
