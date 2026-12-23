/* The end of a dungeon trip: defeat, escape and clear. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "dungeon_results.h"
#include "dungeon_flow.h"
#include "scene_adv_guild.h"
#include "scene1_day_close.h"
#include "scene1_display_menu.h"
#include "scene1_combat_sm.h"
#include "chara_equip.h"
#include "save_bank.h"
#include "save_work.h"
#include "worker_load.h"
#include "sim.h"
#include "stage_load_pulse.h"
#include "stage_gate.h"
#include "fade.h"
#include "scene.h"
#include "tables_item.h"
#include "scene_pause.h"
#include "stage_post_load.h"
#include "scene1_sim.c"
#include "transition.h"

static void tick(int pressed,int held)
{
    g_sim_buttons[0].pressed=pressed;
    g_sim_buttons[0].held=held;
    stage_load_pulse_tick();
    dungeon_results_tick();
    fade_tick();
}

static void check(int kind,int level,int period,int extra,int chara)
{
    worker_load_reset();
    stage_load_pulse_reset();
    display_menu_reset();
    fade_reset();
    day_close_clear();
    scene_adv_guild_reset();
    adv_guild_continue_reset(level);
    chara_equip_set_current_chara(chara);
    uint32_t *w=save_work_dwords_at(0);
    memset(w,0,SAVE_BANK_STRIDE_BYTES);
    memset(w+SAVE_BANK_ITEM_TABLE_DWORD,255,4*SAVE_BANK_ITEM_TABLE_COUNT);
    memset(w+SAVE_BANK_FIELD_SOLD_LIST,255,12*SAVE_BANK_SOLD_LIST_ENTRIES);
    int32_t *gear=(int32_t*)(w+SAVE_BANK_CHARA_BASE_DWORD+1);
    for(int i=0;i<8;i++) {
        for(int j=0;j<10;j++) gear[i*27+j]=-1;
        gear[i*27+5]=320;
    }
    gear[chara*27]=256;
    g_scene1_combat_stage_id=1;
    int floor=kind==3 ? 14 : 4;
    stage_gate_set_next(floor);
    dungeon_flow_stage_reset();
    w[0xb100]=level;
    w[0xb0fc]=period;
    w[0x2ce08/4]=extra;
    w[0xb0f8]=100;
    int *bag=adv_guild_bag(), *brought=adv_guild_bag_brought();
    for(int i=0;i<38;i++) bag[i]=brought[i]=-1;
    bag[0]=64;
    brought[0]=64;
    bag[1]=64;
    bag[2]=128|16;
    bag[3]=192|32;
    g_scene_state=1;
    sim_set_counter_998(0);
    choice_box_reset();
    g_sim_buttons[0].pressed=16;
    g_sim_buttons[0].held=0;
    uint8_t *record=(uint8_t*)w;
    if(kind==1) {
        record[0x2bc88]=1;
        stage_post_load_set_dat_056db0bc(0);
        g_fall_timer=1;
        dungeon_fall_tick();
    } else {
        g_portal_prompt=1;
        g_portal_return=1;
        for(int i=0;i<30 && g_portal_prompt>0;i++) stage_portal_prompt(record);
        assert(!g_portal_prompt);
    }
    assert(g_floor_end_kind==kind);
    for(int i=0;i<119;i++) stage_floor_end(record);
    assert(g_floor_end_timer==119 && g_pause_action==2 && sim_get_counter_998()==1);
    assert(gear[chara*27+19+kind]==1);
    g_scene_state=9;
    dungeon_results_open();
    assert(bag[3]==256 && bag[2]==(kind==1?144:128));
    for(int i=0;i<8;i++) assert(gear[i*27]==320);
    for(int i=0;i<31;i++) { assert(g_results_intro); tick(0,0); }
    assert(!g_results_intro && g_results_kept_all==(kind!=1));
    for(int i=0;i<6;i++) tick(0,0);
    int slots=level>=49?3:level>=15?2:1;
    if(kind==1) {
        for(int i=1;i<=slots;i++) {
            assert(g_results_row==i);
            tick(16,0);
            assert(g_results_picking);
            if(i>1) tick(0,8);
            tick(16,0);
            for(int j=0;j<6;j++) tick(0,0);
            assert(!g_results_picking && g_results_kept[i]==(i==3?144:64));
            tick(0,8);
        }
        assert(!g_results_row);
    }
    tick(kind==1?16:32,0);
    assert(g_results_leaving);
    for(int i=0;i<30 && !worker_load_busy();i++) tick(0,0);
    assert(worker_load_busy() && !g_floor_end_kind && !g_floor_end_timer);
    int count=kind==1 ? slots : 4;
    assert(save_work_item_count(0)==count);
    int expected[]={64,64,128,256};
    for(int i=0;i<count;i++) assert(w[SAVE_BANK_ITEM_TABLE_DWORD+i]==expected[i]);
    assert(w[SAVE_BANK_FIELD_SOLD_COUNT+2]==count-1);
    assert(w[0xb0f8]==100+5*(floor+1)+(kind==1?-30+3*slots:kind==2?10:30));
    assert(w[0xb102]==(kind==1?0:floor));
    assert(w[0xb0fc]==period+1+extra);
    int closing=period+1+extra>=4;
    assert(g_scene_state==(closing?1:8) && day_close_b4e0()==closing);
}

int main(void)
{
    int levels[]={1,14,15,48,49};
    int n=0;
    for(int kind=1;kind<=3;kind++) for(int l=0;l<5;l++)
    for(int p=0;p<4;p++) for(int e=0;e<2;e++) for(int c=0;c<8;c++) {
        check(kind,levels[l],p,e,c);
        transition(n,kind,c);
        ++n;
    }
    printf("%d defeat, escape and clear results passed\n",n);
}
