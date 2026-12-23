/* Buying and selling at the Merchants' Guild: limits, stock and money. */
#include <assert.h>
#include <string.h>
#include "scene_guild.c"

void stock_row(uint32_t *bank,int item,int stock);

int main(void)
{
    uint32_t *bank=save_work_dwords_at(0);
    assert(bank && !save_work_active_slot());
    g_item.count=1;
    g_item.records[0].item_id=1;
    int cases=0;
    const int prices[]={1,70,1500}, stocks[]={1,4,99,100};
    for(int p=0;p<3;p++) for(int k=0;k<4;k++)
    for(int first=0;first<=1;first++) for(int afford=0;afford<=100;afford++) {
        int stock=stocks[k], price=prices[p], gold=afford*price;
        memset(bank,0,SAVE_BANK_STRIDE_BYTES);
        memset(bank+SAVE_BANK_ITEM_TABLE_DWORD,255,4*SAVE_BANK_ITEM_TABLE_COUNT);
        uint8_t *bytes=(uint8_t*)bank;
        bytes[GUILD_FIRSTLEAVE_DONE_OFF]=!first;
        bank[SAVE_BANK_FIELD_GOLD]=gold;
        stock_row(bank,64,stock);
        memset(&s_menu,0,sizeof s_menu);
        s_menu.unit_price=price;
        guild_buy_open_qty_overlay(bank,0);
        int qty=afford<stock ? afford : stock;
        if(qty>99) qty=99;
        if(first && qty>11) qty=11;
        assert((s_menu.mode==8)==(qty>0));
        assert(s_menu.max_qty==qty);
        s_menu.qty=qty ? qty : 1;
        guild_buy_commit(bank);
        assert(guild_gold()==gold-qty*price);
        assert(display_menu_owned_count(bank)==qty && save_work_item_count(0)==qty);
        assert(bank[W_SCORE_TODAY]==(qty ? 3 : 0));
        assert(bytes[GUILD_FIRSTLEAVE_OFF]==(qty!=0));
        int limit=stock==100 ? stock : stock-qty;
        assert(display_menu_stock_cap()==limit);
        assert(*(int16_t*)(bytes+0x295f8)==limit);
        if(qty) {
            stock_row(bank,64,qty);
            s_menu.entries[0]=1;
            s_menu.unit_price=price/2;
            guild_buy_commit(bank);
            assert(!save_work_item_count(0) && !display_menu_owned_count(bank));
            assert(guild_gold()==gold-qty*price+qty*(price/2));
        }
        cases++;
    }
    printf("%d purchase, resale, stock and cash cases passed\n",cases);
}
