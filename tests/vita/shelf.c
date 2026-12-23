#include <assert.h>
#include <string.h>
#include "customer_service.c"

void shelf(void)
{
    uint32_t *w=save_work_dwords_at(0);
    g_scene1_walker_phase2_count=1;
    s_cand_score[0]=70;
    s_cand_kyaku[0]=0;
    g_kyaku.records[0].budget_low=g_kyaku.records[0].budget_high=200;
    int slot=tables_item_find_slot_by_id(&g_item,1);
    assert(slot>=0);
    s_b5a4=64;
    for(int active=0;active<=1;active++) for(int price=99;price<=101;price++){
        memset(w,0,SAVE_BANK_STRIDE_BYTES);
        memset(w+SAVE_BANK_FIELD_SOLD_LIST,255,4*SAVE_BANK_SOLD_LIST_ENTRIES);
        s_cand_flag[0]=active;
        g_item.records[slot].price=price;
        w[CS_SHELF_FLAGS_DWORD]=0x514c0;
        uint32_t *row=w+CS_SHELF_ITEMS_DWORD;
        for(int i=0;i<10;i++) row[i]=64;
        cs_shelf_sales();
        int sold=active && price<100, empty=0;
        for(int i=0;i<10;i++) empty+=row[i]==UINT32_MAX;
        assert(empty==sold && w[SAVE_BANK_FIELD_GOLD]==sold*price);
        assert(w[SAVE_BANK_FIELD_SOLD_COUNT]==sold);
        assert(w[SAVE_BANK_FIELD_SOLD_LIST]==(sold?64:UINT32_MAX));
    }
}
