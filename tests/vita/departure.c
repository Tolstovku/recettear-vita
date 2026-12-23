/* The Adventurers' Guild: who can be hired, fees, bag size, leaving. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "scene_adv_guild.c"
#include "transition.h"

static uint32_t *fresh(void)
{
    worker_load_reset();
    scene_adv_guild_reset();
    uint32_t *w=save_work_dwords_at(0);
    memset(w,0,SAVE_BANK_STRIDE_BYTES);
    memset(w+SAVE_BANK_ITEM_TABLE_DWORD,255,4*SAVE_BANK_ITEM_TABLE_COUNT);
    return w;
}

static void roster(void)
{
    uint8_t *b=(uint8_t*)fresh();
    for (int mask=0;mask<65536;mask++) {
        for(int i=0;i<8;i++) {
            b[0x2bc4c+i]=(mask>>i)&1;
            b[0x2bd18+i]=(mask>>(8+i))&1;
        }
        party_roster_rebuild();
        int n=0;
        for(int i=0;i<8;i++)
            if((mask|(mask>>8))&(1<<i)) assert(party_roster_row_id(++n)==i);
        assert(party_roster_count()==n);
    }
}

static void depart(int id,int level,int group,int floor,int fees,int leave)
{
    static const int base[]={50,100,200,300,500,500,1000,2000};
    static const int boss[]={-1,30,33,38,46,-1};
    uint32_t *w=fresh();
    uint8_t *b=(uint8_t*)w;
    memset(b+B_LOUIE,1,8);
    b[B_DUNGEON2]=b[B_DUNGEON3]=b[B_DUNGEON4]=b[B_DUNGEON4_B]=1;
    b[B_FEES_ON]=fees;
    w[W_LAST_CHARA]=id;
    w[W_MERCHANT_LEVEL]=level;
    w[W_DEEPEST+group]=99;
    w[SAVE_BANK_FIELD_GOLD]=10000;
    int32_t *record=chara_rec(w,id);
    record[0]=3;
    if(group>=1 && group<=4) w[W_CLEARED+20*group+k_floor_cap[group]]=1;
    adv_guild_enter();
    assert(s.chara_row==id+1 && s.dungeons==6 && floor<s.floors[group]);
    int size=level<16 ? 20 : level<23 ? 25 : level<39 ? 30 : 35;
    assert(adv_guild_bag_size()==size);
    for(int k=1;k<=size;k++) assert(adv_guild_bag_slot(k)==-1);
    s_bag[2]=64;
    s_bag[size]=128;
    s.dungeon=group;
    s.floor=floor;
    s.commit=leave ? 2 : 1;
    adv_guild_commit(w);
    assert(worker_load_busy());
    assert(w[W_LAST_CHARA]==id && w[W_LAST_FLOOR]==floor && w[W_LAST_DUNGEON]==group);
    assert(chara_equip_get_current_chara()==id);
    int special=group!=5 && floor==k_floor_cap[group];
    assert(g_scene1_combat_stage_id==(special?5:group));
    assert(stage_gate_get_next()==(special?boss[group]:floor*(group==5?10:5)));
    assert(record[20]==!leave && w[W_PERIOD]==!leave);
    int fee=(base[id]+300)/(level<20?1:2);
    assert(w[SAVE_BANK_FIELD_GOLD]==10000-(fees&&!leave?fee:0));
    if(leave) {
        assert(g_scene_state==8 && save_work_item_count(0)==2);
        assert(w[SAVE_BANK_ITEM_TABLE_DWORD]==64 && w[SAVE_BANK_ITEM_TABLE_DWORD+1]==128);
    } else {
        assert(g_scene_state==1 && save_work_item_count(0)==0);
        assert(s_bag[1]==64 && s_bag[2]==128);
        for(int i=3;i<=size;i++) assert(s_bag[i]==-1);
        assert(b[B_D3_FIRST]==(group==3 && !floor));
    }
}

static void affordability(void)
{
    for(int id=0;id<8;id++) for(int fees=0;fees<=1;fees++)
    for(int delta=-1;delta<=1;delta++) {
        uint32_t *w=fresh();
        uint8_t *b=(uint8_t*)w;
        memset(b+B_LOUIE,1,8);
        b[B_FEES_ON]=fees;
        w[W_LAST_CHARA]=id;
        w[W_MERCHANT_LEVEL]=20;
        chara_rec(w,id)[0]=3;
        w[SAVE_BANK_FIELD_GOLD]=hire_fee(w,id)+delta;
        adv_guild_enter();
        g_sim_buttons[0].pressed=0x10;
        scene_adv_guild_sim();
        g_sim_buttons[0].pressed=0;
        int allow=!id || !fees || delta>=0;
        assert(s.bag_mode==allow && s.chara_open==!allow);
    }
}

int main(void)
{
    roster();
    affordability();
    int n=0;
    int levels[]={1,15,16,19,20,22,23,38,39};
    const int floors[]={1,4,7,11,21,4};
    for(int id=0;id<8;id++) for(int l=0;l<9;l++)
        for(int d=0;d<6;d++) for(int f=0;f<floors[d];f++)
            for(int fee=0;fee<=1;fee++) for(int leave=0;leave<=1;leave++) {
                depart(id,levels[l],d,f,fee,leave);
                transition(n,stage_gate_get_next(),g_scene1_combat_stage_id);
                n++;
            }
    printf("65536 recruitment flag pairs, 48 affordability checks and %d guild departure or cancellation cases passed\n",n);
}
