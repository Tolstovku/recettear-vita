/* Every dungeon floor: layout, stairs, boss gates and the deferred load. */
/* Real portal input, fade, simulation and Vita deferred worker. The host
 * callback builds the next layout without allocating graphics resources. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "scene1_sim.c"
#include "scene1_preload.h"
#include "tables_stage.h"
#include "tables_enemy.h"
#include "tables_enemylist.h"
#include "floor_layout.h"
#include "rng.h"
#include "save_bank.h"
#include "record_hit.h"
#include "actor_table.h"
#include "map_collision.h"
#include "transition.h"
#include "game_file.h"

static int expected, calls, same, changed;
static void load_stage(void)
{
    assert(worker_load_busy() && stage_gate_get_next()==expected);
    assert(g_stage_b4dc==stage_index_for_id(floor_layout_boss_group(g_scene1_combat_stage_id,expected)));
    assert(g_stage_b4dc>=4 && g_stage_b4dc<g_stage.count);
    stage_palette_select(g_stage_b4dc);
    assert(mapcol_maptype());
    dungeon_flow_stage_reset();
    scene1_preload_floor_layout();
    assert(g_floor_w>=3 && g_floor_w<=15 && g_floor_h>=3 && g_floor_h<=15);
    assert(g_floor_ncells>0 && g_floor_ncells<=FLOOR_LIST_MAX);
    calls++;
}

static void step(int group,int floor,int boss,int index)
{
    expected=floor+1;
    worker_load_reset();
    sim_stage_load_reset();
    fade_reset();
    choice_box_reset();
    g_scene_state=SCENE_STATE_INGAME;
    g_scene1_combat_stage_id=group;
    stage_gate_set_next(floor);
    stage_post_load_set_mode_b4d0(boss);
    g_dat_0438b4d4=index;
    uint8_t *w=save_work_bank_at(0);
    memset(w,0,SAVE_BANK_STRIDE_BYTES);
    adv_guild_set_stage(w);
    int before=g_stage_b4dc;
    worker_load_set_alt_cb(load_stage);
    assert(worker_load_get_alt_cb()==load_stage);
    g_portal_return=0;
    g_portal_prompt=1;
    g_sim_buttons[0].pressed=16;
    for(int t=0;t<40 && !sim_stage_load_pending();t++) stage_portal_prompt(w);
    g_sim_buttons[0].pressed=0;
    assert(sim_stage_load_pending() && stage_gate_get_next()==floor);
    assert(g_dat_0438b4d4==(index<0?-1:index+1));
    int elapsed=0;
    while(elapsed<30 && sim_stage_load_pending()){
        sim_step_a();
        transition(group*100+floor,++elapsed,g_stage_b4dc);
    }
    assert(!sim_stage_load_pending() && worker_load_busy());
    assert(sim_stage_load_same()==(before==g_stage_b4dc));
    if(sim_stage_load_same()) same++; else changed++;
    int prior=calls;
    worker_load_run_deferred();
    worker_load_run_deferred();
    transition(group*100+floor,-1,state_hash(g_floor_rooms,sizeof g_floor_rooms));
    assert(calls==prior+1 && !worker_load_busy());
}

static void check_layouts(void)
{
    int layouts=0, bosses=0, reachable=0;
    for(int d=0;d<6;d++) for(int f=0;f<floor_layout_floor_count(d);f++) {
        g_scene1_combat_stage_id=d;
        stage_gate_set_next(f);
        g_stage_b4dc=stage_index_for_id(floor_layout_boss_group(d,f));
        stage_palette_select(g_stage_b4dc);
        assert(mapcol_maptype());
        bosses+=!!stage_gate_query();
        for(int seed=0;seed<32;seed++) {
            rng_seed(1212+seed*3571);
            scene1_preload_floor_layout();
            if(getenv("STATE_TRACE"))
                printf("grid %d %d %d %u %lu %llx %llx\n",d,f,seed,g_rng_seed,rng_call_count(),
                    (unsigned long long)state_hash(g_floor_grid,sizeof g_floor_grid),
                    (unsigned long long)state_hash(g_floor_rooms,sizeof g_floor_rooms));
            int w=g_floor_w,h=g_floor_h;
            assert(w>=3 && w<=15 && h>=3 && h<=15);
            int queue[225],seen[225]={0},start=0,n=0;
            for(int y=0;y<h;y++) for(int x=0;x<w;x++) {
                int open=g_floor_grid[y*w+x]==1;
                assert(open==(g_floor_rooms[y*15+x].type!=-1));
                if(open) {
                    assert(x && y && x<w-1 && y<h-1);
                    start=y*w+x;
                    n++;
                }
            }
            assert(n>0 && n==g_floor_ncells);
            int tail=1;
            queue[0]=start;
            seen[start]=1;
            for(int i=0;i<tail;i++) {
                int cur=queue[i];
                int adj[]={cur-w,cur+w,cur-1,cur+1};
                for(int k=0;k<4;k++) {
                    int j=adj[k];
                    if(!seen[j] && g_floor_grid[j]==1) {
                        seen[j]=1;
                        queue[tail++]=j;
                    }
                }
            }
            assert(tail==n);
            if(!stage_gate_floor_is_checkpoint() && n>2) {
                assert(g_floor_extra_n+2<=FLOOR_MARKS_MAX);
                for(int i=0;i<g_floor_extra_n+2;i++) {
                    int x=g_floor_marks[i][0],y=g_floor_marks[i][1];
                    assert(x>=0 && y>=0 && x<w && y<h && seen[y*w+x]);
                }
                assert(memcmp(g_floor_marks[0],g_floor_marks[1],sizeof g_floor_marks[0]));
                reachable++;
            }
            layouts++;
        }
    }
    assert(layouts==8320);
    printf("%d connected layouts, %d reachable regular exit pairs, %d boss gates\n",layouts,reachable,bosses);
}

static void boss_gate(int mode,int first,int index,int length)
{
    int floor=first+index;
    g_scene1_combat_stage_id=5;
    stage_gate_set_next(floor);
    g_stage_b4dc=stage_index_for_id(floor_layout_boss_group(5,floor));
    stage_palette_select(g_stage_b4dc);
    stage_post_load_set_mode_b4d0(mode);
    g_dat_0438b4d4=index;
    memset(g_actor,0,sizeof g_actor);
    g_actor_alloc_n=0;
    dobj_reset();
    dungeon_flow_stage_reset();
    scene1_preload_floor_layout();
    dungeon5_stage_setup();
    int last=index==length-1;
    dobj_t *obj=&g_dobj[g_dobj_special[0]];
    assert(obj->i[DOBJ_KIND]==(last?6:8) && obj->i[DOBJ_STATE]==3);
    memcpy(g_party.pos[0],obj->f+DOBJ_POS,sizeof(float)*3);
    stage_portal_scan();
    assert(!g_portal_prompt);
    g_event_stage=0;
    g_event_tick=250;
    if(floor!=37) {
        act_seti(&g_actor[0],ACT_INUSE,1);
        dungeon_event_tick();
        assert(obj->i[DOBJ_STATE]==3);
    } else {
        /* The scripted Tielle sequence has its own post-battle phase. */
        g_event_stage=10;
    }
    memset(g_actor,0,sizeof g_actor);
    dungeon_event_tick();
    assert(obj->i[DOBJ_STATE]==0);
    for(int i=0;i<120;i++) {
        --g_dat_0438beb4;
        dobj_rise_tick();
    }
    if(last) {
        int32_t hit[128]={0};
        memcpy(hit+0x5c/4,obj->f+DOBJ_POS,12);
        float reach=2;
        memcpy(hit+0xa8/4,&reach,4);
        hit[0x11c/4]=1;
        record_hit_objects(hit);
        assert(obj->i[DOBJ_STATE]==1);
    }
    memcpy(g_party.pos[0],obj->f+DOBJ_POS,sizeof(float)*3);
    stage_portal_scan();
    assert(g_portal_prompt==1 && g_portal_return==last);
}

int main(void)
{
    static unsigned char buf[1048576];
    size_t len=game_file("idx/stage.idx",buf,sizeof buf);
    tables_parse_stage(buf,len,&g_stage);
    assert(g_stage.count==20);
    tables_enemy_init(g_enemy);
    len=game_file("data/enemylist.txt",buf,sizeof buf);
    tables_parse_enemylist(buf,len,&g_enemylist,g_enemy,ENEMY_COUNT,NULL,NULL);
    check_layouts();
    rng_seed(1212);
    for(int d=0;d<6;d++) {
        int n=d==5 ? 30 : floor_layout_floor_count(d);
        for(int i=0;i<n-1;i++) step(d,i,-1,-1);
    }
    int starts[]={30,33,38,46}, lengths[]={3,5,8,13};
    for(int j=0;j<4;j++) for(int i=0;i<lengths[j]-1;i++) step(5,starts[j]+i,j+1,i);
    for(int j=0;j<4;j++) for(int i=0;i<lengths[j];i++) boss_gate(j+1,starts[j],i,lengths[j]);
    puts("29 boss-run gates, including four final return portals, passed");
    printf("%d stairs loaded once through deferred worker, %d same palette, %d changed\n",calls,same,changed);
}
