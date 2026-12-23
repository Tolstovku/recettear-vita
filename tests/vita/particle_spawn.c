#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "party.h"
#include "scene1_particles_tick.h"
#include "scene1_spawn.h"
#include "scene1_records.h"
#include "rng.h"

static float next(unsigned *s){
    *s=*s*214013u+2531011u;
    return ((*s>>16)&32767)/32768.f;
}
static float value(int v){ float x; memcpy(&x,&v,4);return x; }
int main(void){
    int32_t *a=g_scene1_records_a;
    int supported=0;
    g_scene1_scene_alive=1;
    for(int type=0;type<256;type++){
        scene1_records_reset(1);
        scene1_spawn(0,1.f,2.f,3.f,type,1.f,1);
        int found=a[SCENE1_RECORDS_A_OFF_TYPE]!=-1;
        if(found!=!!SCENE1_SPAWN_TYPE_IMPLEMENTED(type)){
            fprintf(stderr,"Particle 0x%x has allocator=%d but declaration=%d\n",
                    type,found,!!SCENE1_SPAWN_TYPE_IMPLEMENTED(type));
            return 1;
        }
        if(found){
            int32_t initial[SCENE1_RECORDS_A_STRIDE];
            memcpy(initial,a,sizeof initial);
            for(int t=0;t<3;t++) scene1_particles_tick();
            /* Only 148 ages on draw, covered separately by effect_calls.c. */
            assert((memcmp(initial,a,sizeof initial)==0)==(type==148));
        }
        supported+=found;
    }
    printf("Checked all 256 table A particle IDs, %d allocated slots\n",supported);
    for(unsigned seed=0;seed<256;seed++){
        scene1_records_reset(1);
        unsigned r=seed;
        rng_seed(seed);
        scene1_spawn(0,5,5,5,0x21,1,seed-1);
        assert(a[SCENE1_RECORDS_A_OFF_TYPE]==0x21 && !a[SCENE1_RECORDS_A_OFF_AGE]);
        assert(a[SCENE1_RECORDS_A_OFF_PARAM2]==(int)seed-1);
        assert(value(a[7])==next(&r)*0x1.921fb6p+2f);
        assert(value(a[8])==next(&r)*0x1.921fb6p+2f);
        for(int i=3;i<=5;i++) assert(value(a[i])==(next(&r)-.5f)*0x1.eb851ep-6f);
        assert(a[SCENE1_RECORDS_A_STRIDE+SCENE1_RECORDS_A_OFF_TYPE]==-1 && g_rng_seed==r);
    }
    const int types[]={0x41,0x61,0x62,0x72};
    for(int k=0;k<4;k++) for(int p=-1;p<=254;p++){
        scene1_records_reset(1);
        rng_seed(123);
        scene1_spawn(0,1,2,3,types[k],1,p);
        assert(g_rng_seed==123 && a[15]==p && a[13]==0 && a[12]==types[k]);
        assert(a[SCENE1_RECORDS_A_STRIDE+12]==-1);
    }
    scene1_records_reset(1);
    scene1_spawn_trace_reset();
    scene1_spawn(0,5,5,5,0x7fff,1,0);
    assert(a[12]==-1 && g_scene1_spawn_trace_count==1 && g_scene1_spawn_trace[0].type==0x7fff);
    g_scene1_scene_alive=1;
    scene1_spawn(0,0,0,0,0x20,1,0);
    for(int i=0;i<4;i++) scene1_particles_tick();
    int32_t *child=a+SCENE1_RECORDS_A_STRIDE;
    assert(child[12]==0x21 && child[17]==-1);
    a[12]=-1;
    for(int i=1;i<32;i++){
        assert(child[12]==0x21 && child[13]==i);
        scene1_particles_tick();
    }
    assert(child[12]==-1);
    scene1_records_reset(1);
    for(int i=0;i<SCENE1_RECORDS_A_COUNT;i++)a[i*SCENE1_RECORDS_A_STRIDE+12]=1;
    rng_seed(123);
    scene1_spawn(0,0,0,0,0x21,1,-1);
    assert(g_rng_seed==123);
    puts("Retail particle checks passed: 256 cones, 1024 skill effects, lifetime, unsupported ID and full table");
}
