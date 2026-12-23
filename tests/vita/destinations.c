/* The town map: which places are open and where each one leads. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "scene_worldmap.c"
#include "transition.h"

int main(void)
{
    const int modes[]={1,6,14,6,15,13,11};
    int n=0, visits[7]={0};
    for(int seed=0;seed<4;seed++) for(int tier=0;tier<4;tier++)
    for(int day=1;day<=7;day++) for(int time=0;time<4;time++) for(int dest=0;dest<7;dest++){
        uint32_t *w=save_work_dwords_at(0);
        memset(w,0,SAVE_BANK_STRIDE_BYTES);
        rng_seed(44+seed);
        w[WM_DW_DAY]=day;
        w[WM_DW_TOD]=time;
        w[0x2cde0/4]=tier;
        worker_load_reset();
        fade_reset();
        g_scene_state=8;
        scene_worldmap_set_sel_dest(dest);
        scene_worldmap_init_state();
        int allowed=scene_worldmap_dest_state(dest)!=0;
        assert(scene_worldmap_sel_dest()==dest);
        s_entry_timer=11;
        int tick=0;
        while(tick<30 && g_scene_state==8){
            g_sim_buttons[0].pressed=tick?0:16;
            scene_worldmap_sim();
            fade_tick();
            tick++;
        }
        assert(g_scene_state==(allowed?modes[dest]:8));
        assert(!!worker_load_busy()==allowed);
        visits[dest]+=allowed;
        transition(n++,tick,dest);
    }
    for(int i=0;i<7;i++) assert(visits[i]>0);
    printf("%d map destination and closure transitions passed\n",n);
}
