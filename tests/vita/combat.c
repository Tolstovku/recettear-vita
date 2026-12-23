/* Drops, skills, chests, enemy hits, traps and loot pickup. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "dungeon_party.c"
#include "record_hit.h"
#include "scene1_sim.h"
#include "actor_ai.h"
#include "actor_spawn.h"
#include "tables_enemylist.h"
#include "tables_item.h"
#include "scene1_records.h"
#include "scene1_records_c_spawn.h"
#include "stage_post_load.h"
#include "stage_gate.h"
#include "dungeon_objects.h"
#include "game_file.h"

/* STATE_TRACE=1 prints every case, to compare two builds. */
#define TRACE(...) do { if (getenv("STATE_TRACE")) printf(__VA_ARGS__); } while (0)

static int32_t resolve_item(const char *s,void *ctx){return tables_item_resolve(ctx,s);}
static unsigned char buf[1048576];
static void drops(void)
{
    stage_post_load_set_mode_b4d0(-1);
    int found=0,missing=0;
    for(int d=0;d<6;d++){
        g_scene1_combat_stage_id=d;
        for(int i=0;i<ENEMYLIST_SECTIONS_PER_DUNGEON;i++){
            const enemylist_section_t *s=&g_enemylist.sections[d][i];
            if(s->floor_lo<0) break;
            for(int f=s->floor_lo;f<=s->floor_hi;f++){
                stage_gate_set_next(f);
                for(int j=0;j<ENEMYLIST_ENEMY_SLOTS_PER_SECTION;j++){
                    int id=s->enemies[j].enemy_id, v=s->enemies[j].variant;
                    if(id<0) break;
                    for(int k=0;k<3;k++){
                        int item=enemy_drop_pick(id,k,v);
                        if(item>=0){
                            assert(tables_item_find_slot_by_id(&g_item,item)>=0);
                            found++;
                        }else missing++;
                        TRACE("drop %d %d %d %d %d %d\n",d,f,id,v,k,item);
                    }
                }
            }
        }
    }
    fprintf(stderr,"drops %d populated, %d empty\n",found,missing);
    assert(found>0);
}
static void skills(void)
{
    int cases=0;
    for(int c=0;c<8;c++){
        chara_equip_set_current_chara(c);
        int16_t special_cost=17;
        memcpy(save_work_bank_at(0)+0x2ceb0+108*c+0x40,&special_cost,2);
        for(int lv=0;lv<=99;lv++){
            chara_equip_set_chara_level(0,c,lv);
            chara_skills_init_at_stage_load();
            int n=chara_skills_get_count(c);
            assert(n>=1 && n<=5);
            for(int k=0;k<5;k++) for(int sp=0;sp<=32;sp++){
                memset(&g_party,0,sizeof g_party);
                g_party.chr[0]=(int[]){3,27,28,30,40,31,41,42}[c];
                PW(0x56db0c0u).f=sp;
                g_sim_buttons[0].pressed=0x200<<k;
                party_skill_direct();
                int action=PW(0x56db048u).i, left=PW(0x56db0c0u).f;
                if(k>=n || !sp) assert(!action && sp==left);
                const int costs[8][5]={{5,5},{5,5,5},{5,5,5,25,5},{4,5,8,10},
                    {5,20,5},{5,8,10,5},{10,20,30},{17}};
                int spend=k<n && sp>=costs[c][k]?costs[c][k]:0;
                int skill=c==6 && k>0 ? 3-k : k;
                assert(left==sp-spend && action==(spend?4+skill:0));
                assert(left>=0 && left<=sp);
                if(!action) assert(sp==left);
                TRACE("skill %d %d %d %d %d %d %u\n",c,lv,k,sp,action,left,g_rng_seed);
                cases++;
            }
        }
    }
    fprintf(stderr,"skills %d\n",cases);
}
static void chests(void)
{
    uint8_t *w=save_work_bank_at(0);
    g_scene1_combat_stage_id=1;
    stage_gate_set_next(14);
    adv_guild_continue_reset(1);
    int cap=adv_guild_bag_size();
    for(int n=0;n<=cap;n++){
        scene1_records_reset(1);
        scene1_records_counter_scan();
        dobj_reset();
        w[0x2bc77]=0;
        int *bag=adv_guild_bag();
        for(int k=0;k<cap;k++) bag[k]=k<n?64:-1;
        const float p[3]={-40,0,-40},size[3]={1,1,1};
        dobj_spawn(p,size,0,4);
        int32_t r[SCENE1_RECORDS_B_STRIDE]={0};
        r[0]=2;
        r[0x11c/4]=127;
        memcpy(r+0x5c/4,p,12);
        memcpy(r+0xa8/4,size,4);
        record_hit_objects(r);
        scene1_records_counter_scan();
        int open=n<cap;
        assert(w[0x2bc77]==open);
        assert(g_dobj[0].i[DOBJ_STATE]==(open?2:0));
        assert(g_scene1_records_c_count==open);
        if(open){
            int32_t *item=g_scene1_records_c;
            assert(item[10]==3020 && item[16]==2);
            assert(party_bag_full()==(n==cap-1));
            for(int tick=0;tick<120;tick++) table_c_tick();
            assert(bag[n]==-1 && item[11]==120);
            table_c_tick();
            assert(item[10]==-1 && bag[n]==(3013<<6));
        }
        record_hit_objects(r);
        scene1_records_counter_scan();
        assert(!g_scene1_records_c_count);
        TRACE("chest %d %d %d %u\n",n,open,bag[cap-1],g_rng_seed);
    }
}
static actor_t *enemy(int type,int weak)
{
    actor_spawn_reset();
    scene1_records_reset(1);
    scene1_records_counter_scan();
    memset(&g_party,0,sizeof g_party);
    g_party.chr[0]=3;
    chara_equip_set_current_chara(0);
    PW(0x56db0bcu).f=100;
    PW(0x56db0acu).i=24;
    PW(0x56db0b4u).i=28;
    g_scene1_combat_stage_id=0;
    stage_gate_set_next(0);
    actor_stage_t st={0,0,-1,0,weak};
    actor_t *a=actor_spawn_enemy(&st,0,0,0,type);
    assert(a && act_geti(a,ACT_INUSE)==1 && act_getf(a,ACT_HP)>0);
    return a;
}
static void encounters(void)
{
    int types=0, strikes=0;
    dobj_reset();
    for(int t=0;t<ENEMY_COUNT;t++){
        if(g_enemy[t].hp<=0) continue;
        types++;
        for(int weak=0;weak<2;weak++){
            actor_t *a=enemy(t,weak);
            float hp=act_getf(a,ACT_HP);
            actor_damage(a,1,0);
            assert(act_getf(a,ACT_HP)>=0 && act_getf(a,ACT_HP)<=hp);
            actor_damage(a,(int)hp+2,0);
            if(t!=73 || hp*5/6<1) assert(act_getf(a,ACT_HP)==0);
            else assert(act_getf(a,ACT_HP)>0);
            TRACE("hp %d %g %g %u\n",t,hp,act_getf(a,ACT_HP),g_rng_seed);
        }
        actor_t *a=enemy(t,0);
        for(int tick=0;tick<60;tick++){
            g_party.pos[0][0]=tick<30?3:10;
            actor_ai_alive(a);
            TRACE("ai %d %d %d %d %d %d %u\n",t,tick,act_geti(a,ACT_INUSE),
                act_geti(a,ACT_ANIM),act_geti(a,0xa54),act_geti(a,0xa58),g_rng_seed);
        }
    }
    for(int spell=0;spell<3;spell++) for(int critical=0;critical<2;critical++)
    for(int seed=1;seed<=64;seed++){
        rng_seed(seed);
        actor_t *a=enemy(0,0);
        act_setf(a,ACT_HP,500);
        act_setf(a,ACT_HP_MAX,500);
        act_setf(a,0xabc,1);
        act_setf(a,0xab8,1);
        int32_t slot[SCENE1_RECORDS_B_STRIDE]={0};
        slot[0]=(int[]){2,0x12,0x3e}[spell];
        slot[0x11c/4]=243;
        slot[0xb8/4]=critical;
        const float f=1,far=100;
        memcpy(slot+0x5c/4,&far,4);
        memcpy(slot+0xa8/4,&f,4);
        memcpy(slot+0xb4/4,&f,4);
        assert(!record_hit_actors(slot) && act_getf(a,ACT_HP)==500);
        memcpy(slot+0x5c/4,&f,4);
        assert(record_hit_actors(slot));
        float hp=act_getf(a,ACT_HP);
        assert(hp<500 && hp>0);
        assert(!record_hit_actors(slot) && act_getf(a,ACT_HP)==hp);
        TRACE("hit %d %d %d %g %u\n",spell,critical,seed,hp,g_rng_seed);
        strikes++;
    }
    fprintf(stderr,"%d enemy types and %d hit cases\n",types,strikes);
}
static void incoming(void)
{
    int guards=0, hits=0;
    for(int c=0;c<8;c++) for(int front=0;front<=1;front++)
    for(int kind=0;kind<5;kind++) for(int seed=1;seed<=32;seed++){
        rng_seed(seed);
        actor_t *a=enemy(0,0);
        chara_equip_set_current_chara(c);
        g_party.chr[0]=(int[]){3,27,28,30,40,31,41,42}[c];
        if(c==1) PW(0x56dae30u).i=12;
        int32_t slot[SCENE1_RECORDS_B_STRIDE]={0};
        slot[0]=(int[]){0xb,0x12,0x56,0x1f,0x11}[kind];
        slot[1]=1;
        slot[0x14/4]=(int32_t)(intptr_t)a;
        float f=1,z=front?1:-1;
        memcpy(slot+0x64/4,&z,4);
        memcpy(slot+0xa8/4,&f,4);
        memcpy(slot+0xb4/4,&f,4);
        g_scene1_ingame_paused_flag=1;
        assert(!record_sm_tick(slot) && PW(0x56db0bcu).f==100);
        g_scene1_ingame_paused_flag=0;
        int guard=front && (c==1 || ((c==0 || c==5) && kind==2) || (c==0 && kind==3));
        int ret=record_sm_tick(slot);
        assert(ret==(guard?2:1));
        assert(PW(0x56db0f4u).i==(guard?15:30));
        float hp=PW(0x56db0bcu).f;
        assert(guard?hp==100:hp<100);
        assert(!record_sm_tick(slot) && PW(0x56db0bcu).f==hp);
        if(guard) guards++; else hits++;
        TRACE("incoming %d %d %d %d %d %g %u\n",c,front,kind,seed,ret,hp,g_rng_seed);
    }
    fprintf(stderr,"%d guarded and %d unguarded hits\n",guards,hits);
}
static void traps(void)
{
    for(int disable=0;disable<2;disable++) for(int kind=0;kind<8;kind++)
    for(int seed=1;seed<=32;seed++){
        rng_seed(seed);
        dobj_reset();
        actor_spawn_reset();
        scene1_records_reset(1);
        memset(&g_party,0,sizeof g_party);
        save_work_bank_at(0)[0x2bd20]=disable;
        int trap=(int[]){1,3,4,5,6,8,9,10}[kind];
        int fired=chest_trap(-40,-40,trap);
        scene1_records_counter_scan();
        int actors=0;
        for(int i=0;i<ACTOR_COUNT;i++) actors+=act_geti(&g_actor[i],ACT_INUSE)!=0;
        if(disable) assert(!fired && !actors && !g_scene1_records_b_count);
        TRACE("trap %d %d %d %d %d %d %u\n",disable,trap,seed,fired,actors,g_scene1_records_b_count,g_rng_seed);
    }
}
static void ground_loot(void)
{
    for(int tier=0;tier<4;tier++) for(int rare=0;rare<=1;rare++)
    for(int n=0;n<=20+tier*5;n++) for(int far=0;far<=1;far++){
        memset(&g_party,0,sizeof g_party);
        adv_guild_continue_reset((int[]){1,16,23,39}[tier]);
        int cap=adv_guild_bag_size();
        assert(cap==20+tier*5);
        int *bag=adv_guild_bag();
        for(int k=0;k<n;k++) assert(party_bag_add(64,cap));
        scene1_records_reset(1);
        scene1_records_c_spawn_world_drop_default(0,far?1.5f:1.49f,0,0,8,1,0,rare,0);
        scene1_records_counter_scan();
        assert(g_scene1_records_c_count==1);
        int *slot=g_scene1_records_c;
        int grade=slot[15];
        assert(grade>=0 && grade<=4);
        PW(0x56db084u).i=1;
        party_pickups();
        int got=n<cap && !far;
        assert(slot[10]==(got?-1:8));
        if(n<cap) assert(bag[n]==(got?(64|(rare<<4)|grade):-1));
        for(int k=0;k<n;k++) assert(bag[k]==64);
        TRACE("ground %d %d %d %d %d %d %u\n",tier,n,rare,far,got,grade,g_rng_seed);
    }
}
int main(void)
{
    size_t len=game_file("data/item.txt",buf,sizeof buf);
    tables_parse_item(buf,len,&g_item);
    assert(g_item.count==571);
    tables_enemy_init(g_enemy);
    len=game_file("data/enemy.txt",buf,sizeof buf);
    tables_parse_enemy(buf,len,g_enemy,resolve_item,&g_item);
    len=game_file("data/enemylist.txt",buf,sizeof buf);
    tables_parse_enemylist(buf,len,&g_enemylist,g_enemy,ENEMY_COUNT,resolve_item,&g_item);
    rng_seed(771);
    drops();
    skills();
    chests();
    encounters();
    incoming();
    traps();
    ground_loot();
}
