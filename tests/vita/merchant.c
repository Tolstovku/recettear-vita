/* Merchant level unlocks, item fusion, equipment, vending machines, shelf sales. */
#include <assert.h>
#include <string.h>
#include "scene_guild.c"
#include "scene1_top_hud.h"

#include "scene_pause.h"
#include "scene_adv_guild.h"
#include "chara_equip.h"
#include "customer_service.h"
#include "game_file.h"

static int equipment(uint32_t *w)
{
    int equipped=0;
    int *bag=adv_guild_bag();
    for(int c=0;c<8;c++){
        int before=equipped;
        chara_equip_set_current_chara(c);
        int32_t *eq=(int32_t *)((uint8_t *)w+0x2ceb4+108*c);
        for(int i=0;i<g_item.count;i++){
            int id=g_item.records[i].item_id;
            if(id<0 || g_item.records[i].price<0) continue;
            int handle=id<<6;
            int32_t stats[4]={0};
            chara_equip_item_stats(handle,stats);
            for(int lock=0;lock<2;lock++){
                memset(eq,255,5*sizeof(*eq));
                memset(bag,255,adv_guild_bag_size()*sizeof(*bag));
                bag[0]=handle|(lock<<4);
                int target=-1;
                if(!lock && stats[0]+stats[1]+stats[2]+stats[3]>0)
                    for(int k=0;k<5;k++) if(item_equip_check(c,k,handle)){target=k;break;}
                pause_equip_optimum();
                for(int k=0;k<5;k++) assert(eq[k]==(k==target?handle:-1));
                assert(bag[0]==(target<0?(handle|(lock<<4)):-1));
                if(target>=0){
                    equipped++;
                    pause_equip_optimum();
                    assert(eq[target]==handle && bag[0]==-1);
                }
            }
        }
        assert(equipped>before);
    }
    return equipped;
}

void shelf(void);
void vending(void);
static int32_t resolve(const char *name,void *user)
{
    int id=tables_item_resolve(user,name);
    return id<0 ? -1 : tables_item_find_slot_by_id(user,id);
}
static void unlocks(uint32_t *w)
{
    for(int lv=0;lv<=98;lv++){
        w[SAVE_BANK_FIELD_MERCHANT_LEVEL]=lv;
        for(int tier=0;tier<4;tier++){
            w[GUILD_TIER_DWORD]=tier;
            s_variant=1;
            scene_guild_build_table();
            assert(s_menu.count==3 && s_menu.entries[0]==0 && s_menu.entries[1]==1 && s_menu.entries[2]==5);
            s_variant=0;
            scene_guild_build_table();
            int pos=0;
            assert(s_menu.entries[pos++]==0 && s_menu.entries[pos++]==1);
            if(lv>=4) assert(s_menu.entries[pos++]==3);
            if(lv>=(int[]){11,19,25,99}[tier]) assert(s_menu.entries[pos++]==6);
            assert(s_menu.entries[pos++]==2 && s_menu.entries[pos++]==4 && pos==s_menu.count);
        }
        scene_guild_enter_reset();
        const int thresholds[]={0,4,12,18,24,29};
        for(int i=0;i<g_gousei.count;i++){
            int rank=g_gousei.records[i].rank;
            assert(rank>=1 && rank<=5);
            assert((i<s_menu.f_count)==(lv>=thresholds[rank]));
        }
        w[SAVE_BANK_FIELD_MERCHANT_XP_START]=0;
        w[SAVE_BANK_FIELD_MERCHANT_XP_END]=100;
        scene1_top_hud_xp_snap(99);
        w[SAVE_BANK_FIELD_MERCHANT_EXP]=99;
        scene1_top_hud_xp_tick(w);
        assert(w[SAVE_BANK_FIELD_MERCHANT_LEVEL]==lv);
        w[SAVE_BANK_FIELD_MERCHANT_EXP]=101;
        scene1_top_hud_xp_tick(w);
        if(lv<98){
            assert(w[SAVE_BANK_FIELD_MERCHANT_LEVEL]==lv+1);
            assert(w[SAVE_BANK_FIELD_MERCHANT_XP_START]==100);
            assert(w[SAVE_BANK_FIELD_MERCHANT_XP_END]==100+(lv+3)*50);
        }else assert(w[SAVE_BANK_FIELD_MERCHANT_LEVEL]==98 && w[SAVE_BANK_FIELD_MERCHANT_EXP]==100);
    }
}
int main(void)
{
    static unsigned char data[512*1024];
    tables_parse_item(data,game_file("data/item.txt",data,sizeof data),&g_item);
    tables_parse_gousei(data,game_file("data/gousei.txt",data,sizeof data),&g_gousei,resolve,&g_item);
    assert(g_item.count==571 && g_gousei.count==101);
    uint32_t *w=save_work_dwords_at(0);
    unlocks(w);
    for(int i=0;i<g_gousei.count;i++){
        gousei_record_t *g=&g_gousei.records[i];
        assert(g->output_id>=0 && g->output_id<g_item.count);
        assert(g->ingredient_id[3]==-1 && g->ingredient_id[4]==-1);
        for(int bonus=0;bonus<=15;bonus+=bonus?14:1) for(int missing=0;missing<2;missing++){
            memset(w,0,SAVE_BANK_STRIDE_BYTES);
            memset(w+SAVE_BANK_ITEM_TABLE_DWORD,255,4*SAVE_BANK_ITEM_TABLE_COUNT);
            int total=0;
            for(int j=0;j<3;j++){
                int slot=g->ingredient_id[j];
                if(slot==-1) continue;
                assert(slot>=0 && slot<g_item.count);
                for(int k=0;k<g->ingredient_count[j]-(missing && !j);k++){
                    display_menu_inventory_return(w,(g_item.records[slot].item_id<<6)|bonus);
                    total++;
                }
            }
            assert(save_work_item_count(0)==total);
            choice_box_reset();
            memset(&s_menu,0,sizeof s_menu);
            s_menu.entries[0]=3;
            s_menu.entry_tick=30;
            s_menu.f_cursor=i;
            s_menu.f_count=g_gousei.count;
            g_sim_buttons[0].pressed=16;
            scene_guild_sim();
            if(missing){
                assert(!s_menu.mode && !guild_fused(w,i) && save_work_item_count(0)==total);
                continue;
            }
            assert(s_menu.mode==5);
            for(int t=0;t<90 && s_menu.mode==5;t++) scene_guild_sim();
            assert(s_menu.mode==6 && guild_fused(w,i));
            int plus=total*bonus>15?15:total*bonus;
            assert(s_menu.f_plus==plus && save_work_item_count(0)==1);
            assert(w[SAVE_BANK_ITEM_TABLE_DWORD]==(g_item.records[g->output_id].item_id<<6)+plus);
        }
    }
    int swaps=equipment(w);
    vending();
    shelf();
    printf("merchant: 99 levels, 792 menu checks, %d fusion cases, %d gear swaps, 1188 placement attempts, 6 sale cases passed\n",g_gousei.count*6,swaps);
}
