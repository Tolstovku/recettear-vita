/*
 * sim_cost_wrap.c — link-wrapper entry points for VITA_SIM_COST=ON.
 * CMake adds one -Wl,--wrap=<name> per function below.  Each wrapper
 * enters/leaves a sim_cost bucket; sim_cost_enter/leave early-return when
 * no tick is active, so calls from render/load paths cost only a branch.
 */
#include "sim_cost.h"

#ifdef VITA_SIM_COST

#include <stdbool.h>
#include <stdint.h>

#define SC_WRAP_VOID(name, bucket) \
    void __real_##name(void); \
    void __wrap_##name(void) \
    { \
        sim_cost_enter(bucket); \
        __real_##name(); \
        sim_cost_leave(bucket); \
    }

SC_WRAP_VOID(sim_step_a, SC_SIM)
SC_WRAP_VOID(scene1_ingame_tick, SC_INGAME)
SC_WRAP_VOID(scene1_particles_tick, SC_PARTICLES)
SC_WRAP_VOID(scene1_records_b_tick, SC_RECORDS_B)
SC_WRAP_VOID(table_c_tick, SC_RECORDS_C)
SC_WRAP_VOID(actor_pass, SC_AI)
SC_WRAP_VOID(actor_bone_timers_tick, SC_ANIM)
SC_WRAP_VOID(scene1_player_ctrl_tick, SC_PLAYER)
SC_WRAP_VOID(dungeon_player_tick, SC_PLAYER)
SC_WRAP_VOID(party_tick, SC_PARTY)
SC_WRAP_VOID(actor_say_tick, SC_ACTOR_SAY)
SC_WRAP_VOID(dungeon_event_tick, SC_EVENT)
SC_WRAP_VOID(scene1_tutorial_dispatch_tick, SC_TUTORIAL)
SC_WRAP_VOID(scene1_intro_dialogue_fade_kick, SC_DIALOGUE)
SC_WRAP_VOID(dobj_tick, SC_OBJECTS)
SC_WRAP_VOID(trap_spots_tick, SC_TRAPS)
SC_WRAP_VOID(dungeon_fall_tick, SC_DUNGEON)
SC_WRAP_VOID(worker_load_run_deferred, SC_LOADING)
SC_WRAP_VOID(music_step_default, SC_AUDIO)

/* HUD per-tick animators (sim-side only; render is not inside a tick). */
SC_WRAP_VOID(speech_bubble_tick, SC_HUD)
SC_WRAP_VOID(dungeon_title_banner_tick, SC_HUD)
SC_WRAP_VOID(party_got_item_tick, SC_HUD)
SC_WRAP_VOID(title_save_dialog_anim_tick, SC_HUD)
SC_WRAP_VOID(scene1_hud_slide_tick, SC_HUD)
SC_WRAP_VOID(scene1_top_hud_shake_tick, SC_HUD)
SC_WRAP_VOID(scene1_top_hud_tooltip_off, SC_HUD)

void __real_scene1_top_hud_xp_tick(uint32_t *bankw);
void __wrap_scene1_top_hud_xp_tick(uint32_t *bankw)
{
    sim_cost_enter(SC_HUD);
    __real_scene1_top_hud_xp_tick(bankw);
    sim_cost_leave(SC_HUD);
}

void __real_scene1_top_hud_money_tick(int bank_gold);
void __wrap_scene1_top_hud_money_tick(int bank_gold)
{
    sim_cost_enter(SC_HUD);
    __real_scene1_top_hud_money_tick(bank_gold);
    sim_cost_leave(SC_HUD);
}

void __real_scene1_top_hud_worldmap_tooltip_tick(int sel_dest, int return_pending);
void __wrap_scene1_top_hud_worldmap_tooltip_tick(int sel_dest, int return_pending)
{
    sim_cost_enter(SC_HUD);
    __real_scene1_top_hud_worldmap_tooltip_tick(sel_dest, return_pending);
    sim_cost_leave(SC_HUD);
}

void __real_scene1_top_hud_house_tooltip_tick(int shop_stage, int cc08, int cursor);
void __wrap_scene1_top_hud_house_tooltip_tick(int shop_stage, int cc08, int cursor)
{
    sim_cost_enter(SC_HUD);
    __real_scene1_top_hud_house_tooltip_tick(shop_stage, cc08, cursor);
    sim_cost_leave(SC_HUD);
}

void __real_scene1_intro_dialogue_tick(uint16_t held);
void __wrap_scene1_intro_dialogue_tick(uint16_t held)
{
    sim_cost_enter(SC_DIALOGUE);
    __real_scene1_intro_dialogue_tick(held);
    sim_cost_leave(SC_DIALOGUE);
}

int __real_audio_play_se_by_id(uint16_t id);
int __wrap_audio_play_se_by_id(uint16_t id)
{
    sim_cost_enter(SC_AUDIO);
    int r = __real_audio_play_se_by_id(id);
    sim_cost_leave(SC_AUDIO);
    return r;
}

int __real_audio_play_se_file(const char *path);
int __wrap_audio_play_se_file(const char *path)
{
    sim_cost_enter(SC_AUDIO);
    int r = __real_audio_play_se_file(path);
    sim_cost_leave(SC_AUDIO);
    return r;
}

bool __real_input_vita_poll(void *input);
bool __wrap_input_vita_poll(void *input)
{
    sim_cost_enter(SC_INPUT);
    bool r = __real_input_vita_poll(input);
    sim_cost_leave(SC_INPUT);
    return r;
}

int __real_mapcol_ground(float x, float y, float z, void *out);
int __wrap_mapcol_ground(float x, float y, float z, void *out)
{
    sim_cost_enter(SC_COLLISION);
    int r = __real_mapcol_ground(x, y, z, out);
    sim_cost_leave(SC_COLLISION);
    return r;
}

int __real_mapcol_ray(float px, float py, float pz,
                      float dx, float dy, float dz,
                      float *frac, void *out);
int __wrap_mapcol_ray(float px, float py, float pz,
                      float dx, float dy, float dz,
                      float *frac, void *out)
{
    sim_cost_enter(SC_COLLISION);
    int r = __real_mapcol_ray(px, py, pz, dx, dy, dz, frac, out);
    sim_cost_leave(SC_COLLISION);
    return r;
}

#endif /* VITA_SIM_COST */
