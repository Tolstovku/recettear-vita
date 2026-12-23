/* Retail 410bad..410bdd calls orb_kind then the nine-argument world drop.
 * Keep the original trace assertion and check actual gameplay side effects. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "party.h"
#include "dungeon_party.h"
#include "vita/party_pass.h"
#include "scene1_particles_tick.h"
#include "scene1_spawn.h"
#include "scene1_records_c_spawn.h"
#include "record_hit.h"
#include "rng.h"
static unsigned step(unsigned x){return x*0x343fdu+0x269ec3u;}
static float number(int32_t v){float x; memcpy(&x,&v,4); return x;}
int main(void){
    assert(PARTY_RECS==10);
    party_stage_reset();
    assert(vita_party_model_slot(&g_party)==-1);
    for(int slot=0;slot<PARTY_RECS;slot++){
        g_party.recs[slot][0]=slot;
        assert(vita_party_model_slot(&g_party)==slot);
        party_stage_reset();
        assert(vita_party_model_slot(&g_party)==-1);
    }
    puts("All ten party model slots detected and cleared on stage reset");
    for(int occupied=0;occupied<=136;occupied+=68) for(int seed=0;seed<256;seed++){
        memset(&g_party,0,sizeof g_party);
        scene1_records_reset(1);
        g_scene1_scene_alive=1;
        g_orb_pick_n=0;
        scene1_mesh_emit_trace_reset();
        int32_t *a=g_scene1_records_a;
        a[SCENE1_RECORDS_A_OFF_TYPE]=0x6e;
        a[SCENE1_RECORDS_A_OFF_AGE]=98;
        a[SCENE1_RECORDS_A_OFF_POS_X]=0x3f800000;
        a[SCENE1_RECORDS_A_OFF_VEL_X]=0x3f000000;
        int32_t *c=g_scene1_records_c;
        for(int i=0;i<occupied;i++,c+=SCENE1_RECORDS_C_STRIDE)c[SCENE1_RECORDS_C_OFF_TYPE]=7;
        rng_seed(seed);
        unsigned long before=rng_call_count();
        scene1_particles_tick();
        assert(!g_orb_pick_n && !g_scene1_mesh_emit_trace_count);
        scene1_particles_tick();
        assert(g_orb_pick_n==1 && g_scene1_mesh_emit_trace_count==1);
        unsigned state=step(seed);
        int kind=((state>>16)+1)&3;
        assert(g_scene1_mesh_emit_trace[0].mesh_id==kind);
        if(occupied<136){
            assert(c[SCENE1_RECORDS_C_OFF_TYPE]==kind);
            assert(c[SCENE1_RECORDS_C_OFF_OWNER]==(int32_t)(intptr_t)&g_party);
            assert(number(c[SCENE1_RECORDS_C_OFF_POS_X])==2.f);
            state=step(state);
            assert(c[SCENE1_RECORDS_C_OFF_AGE]==((state>>16)&7));
            for(int j=0;j<3;j++){
                assert(number(c[SCENE1_RECORDS_C_OFF_VEL_X+j])==0.f);
                state=step(state);
            }
        } else assert(c[SCENE1_RECORDS_C_OFF_TYPE]==-1);
        scene1_particles_tick();
        assert(g_orb_pick_n==1 && g_scene1_mesh_emit_trace_count==1);
        assert(g_rng_seed==state && rng_call_count()-before==(occupied<136?5:1));
    }
    for(int pref=0;pref<4;pref++) for(int seed=0;seed<16;seed++){
        memset(&g_party,0,sizeof g_party);
        scene1_records_reset(1);
        g_scene1_scene_alive=1;
        g_orb_pick_n=0;
        scene1_mesh_emit_trace_reset();
        const unsigned offsets[]={0x56db09c,0x56db09a,0x56db09b,0x56db09d};
        unsigned addr=offsets[pref];
        PW(addr&~3u).i=1u<<((addr%4)*8);
        rng_seed(seed);
        scene1_spawn(0,1.f,2.f,3.f,0x6e,1.f,0);
        int32_t *a=g_scene1_records_a,*c=g_scene1_records_c;
        assert(a[SCENE1_RECORDS_A_OFF_TYPE]==0x6e);
        for(int age=1;age<=116;age++){
            scene1_particles_tick();
            assert(g_orb_pick_n==(age>=100));
            assert(c[SCENE1_RECORDS_C_OFF_TYPE]==(age<100?-1:(pref+1)%4));
            assert(a[SCENE1_RECORDS_A_OFF_TYPE]==(age<116?0x6e:-1));
            if(age==100) for(int k=0;k<3;k++)
                assert(c[SCENE1_RECORDS_C_OFF_POS_X+k]==a[SCENE1_RECORDS_A_OFF_POS_X+k]);
        }
    }
    puts("64 complete particle lifetimes passed across four party preferences");
    puts("768 retail orb cases passed across ticks 99-101, including capped tables and RNG state");
}
