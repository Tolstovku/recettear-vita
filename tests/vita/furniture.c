/* Moved shop furniture also moves its collision; the shop camera. */
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include "stage_palette.h"
#include "tables_stage.h"
#include "map_collision.h"
#include "scene1_walker_pass_init.h"
#include "scene1_postload.h"
#include "scene1_shop_display.h"
#include "save_work.h"

#include "scene1_camera.h"
#include "scene1_particles_tick.h"
#include "rng.h"
#include "vita/camera_step.h"
#include "party.h"
#include "dungeon_objects.h"
#include "party_move.h"
#include <string.h>
#include "game_file.h"

static void camera_tick(int tick)
{
    static float view[16];
    int pause=tick%23==9, counter=tick%31==12;
    vita_camera_step(view,counter,pause);
    if(getenv("MOTION_TRACE")){
        printf("%d %d %u %lu %d",g_stage_b4dc,tick,g_rng_seed,rng_call_count(),g_scene1_camera_sample_counter);
        for(int k=0;k<3;k++) printf(" %.9g",g_party.pos[0][k]);
        for(int k=0;k<3;k++) printf(" %.9g %.9g",g_scene1_camera_eye[k],g_scene1_camera_lookat[k]);
        for(int k=0;k<16;k++) printf(" %.9g %.9g",view[k],g_scene1_camera_orient[k]);
        puts("");
    }
}

static float walk(int slot,int move,int row)
{
    g_mapcol_objs.slot[0]=0;
    g_scene1_walker_phase2_mesh_type[0]=slot;
    g_scene1_walker_phase2_rot_y[0]=0;
    scene1_postload_mapcol_objs_from_walker();
    uint32_t *org=save_work_dwords_at(0)+SHOP_DISPLAY_FURNITURE_ORIGINS;
    org[0]=move?12:4;
    org[1]=row;
    shop_display_tables_place();
    dobj_reset();
    memset(&g_party,0,sizeof g_party);
    g_party.chr[1]=-1;
    g_party.pos[0][0]=-6;
    g_party.pos[0][2]=2*row-6+(slot==4);
    scene1_camera_init();
    scene1_camera_snap_next();
    for(int i=0;i<80;i++){
        g_party.vel[0][0]=0.1f;
        party_move();
        camera_tick(i);
    }
    return g_party.pos[0][0];
}

int main(void)
{
    rng_seed(12345);
    static unsigned char buf[1048576];
    size_t len=game_file("idx/stage.idx",buf,sizeof buf);
    tables_parse_stage(buf,len,&g_stage);
    assert(g_stage.count==20);
    assert(!chdir(OPENRECET_ROOT "/vendor/original"));
    for(int stage=0;stage<4;stage++){
        g_stage_b4dc=stage;
        stage_palette_load_for_stage();
        assert(mapcol_maptype()==0);
        assert(g_stage.records[stage].map_count==11);
        for(int slot=0;slot<11;slot++) assert(g_mapcol_slot[slot].count>0);
        g_scene1_walker_phase1_count=1;
        g_mapcol_objs.slot[0]=19;
        g_scene1_walker_phase2_count=1;
        uint32_t *org=save_work_dwords_at(0)+SHOP_DISPLAY_FURNITURE_ORIGINS;
        for(int slot=3;slot<=10;slot++) for(int rot=0;rot<4;rot++){
            g_scene1_walker_phase2_mesh_type[0]=slot;
            g_scene1_walker_phase2_rot_y[0]=rot*1.57079632679f;
            scene1_postload_mapcol_objs_from_walker();
            float previous[16][17]={0};
            int hits=0;
            for(int move=0;move<2;move++){
                org[0]=4+move*8;
                org[1]=3;
                shop_display_tables_place();
                assert(g_mapcol_objs.x[5]==16*move && g_mapcol_objs.z[5]==0);
                assert(g_scene1_walker_phase2_pos_x[0]==g_mapcol_objs.x[5]);
                mapcol_hit_t hit;
                float frac;
                float start=16*move-6;
                for(int j=0;j<16;j++) for(int k=0;k<17;k++){
                    float y=0.25f*(j+1),z=0.5f*(k-8);
                    int ok=mapcol_ray(start,y,z,12,0,0,&frac,&hit);
                    if(ok){
                        assert(hit.slot==slot && hit.obj==1 && frac>0 && frac<1);
                        if(!move) hits++;
                    }
                    if(move){
                        assert((ok?frac:0)==previous[j][k]);
                        assert(!mapcol_ray(-6,y,z,12,0,0,&frac,&hit));
                    }else previous[j][k]=ok?frac:0;
                }
            }

            assert(hits>0);
        }
        for(int slot=3;slot<=4;slot++){
            for(int row=3;row<=4;row++){
                float blocked=walk(slot,0,row), clear=walk(slot,1,row);
                assert(blocked>-6 && blocked<(slot==3?-2:-4));
                assert(clear>1.99f && clear<2.01f);
            }
        }
    }
    for(int stage=4;stage<20;stage++){
        g_stage_b4dc=stage;
        stage_palette_select(stage);
        scene1_camera_init();
        scene1_camera_snap_next();
        for(int t=0;t<240;t++){
            g_party.pos[0][0]=100+(t%50)*0.125f;
            g_party.pos[0][1]=(t%30)*0.0625f;
            g_party.pos[0][2]=100+t*0.125f;
            g_scene1_camera_yaw=(t/30)*0.7853981634f;
            camera_tick(t);
        }
    }
    if(!getenv("MOTION_TRACE")) puts("128 collision relocation cases and 16 paired table walks passed");
}
