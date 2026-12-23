#include <assert.h>
#include <string.h>
#include "scene1_shop_display.c"

void vending(void)
{
    uint32_t *w=save_work_dwords_at(0);
    display_menu_reset(); display_menu_detail_close();
    g_scene1_walker_phase2_count=4;
    for(int lv=0;lv<=98;lv++) for(int type=0;type<3;type++){
        memset(w,0,SAVE_BANK_STRIDE_BYTES);
        memset(w+SAVE_BANK_ITEM_TABLE_DWORD,255,4*SAVE_BANK_ITEM_TABLE_COUNT);
        memset(w+SAVE_BANK_FIELD_DISPLAY_GRID,255,4*SHOP_DISPLAY_GRID_CELLS);
        memset(w+SHOP_DISPLAY_SHELF_ITEMS,255,4*SHOP_DISPLAY_SHELF_SLOTS*4);
        w[SAVE_BANK_FIELD_MERCHANT_LEVEL]=lv;
        int machine=0x51440+64*type;
        for(int k=0;k<4;k++){
            w[SHOP_DISPLAY_FURNITURE_ORIGINS+2*k]=4*k;
            g_scene1_walker_phase2_mesh_type[k]=3;
        }
        for(int k=0;k<4;k++){
            s_cbfc=4*k;
            s_cc00=0;
            assert(shop_display_furniture_index(s_cbfc,s_cc00)==k);
            display_menu_inventory_return(w,machine);
            int expect=lv<14?SHOP_VENDER_LEVEL:lv<21 && k==3?SHOP_VENDER_LIMIT:SHOP_VENDER_PLACED;
            assert(shop_vender_place(w,machine)==expect);
            assert(w[SHOP_DISPLAY_SUPPRESS_FLAGS+k]==(expect?0:machine));
            assert(w[SAVE_BANK_FIELD_DISPLAY_GRID+4*k]==(expect?UINT32_MAX:machine));
            assert(save_work_item_count(0)==(lv<14?k+1:!!expect));
        }
        if(lv<14) continue;
        s_cbfc=s_cc00=0;
        shop_vender_menu_open(0,1);
        assert(shop_vender_menu_last()==7+2*type);
        int n=6+2*type, before=save_work_item_count(0);
        for(int i=0;i<n;i++) w[SHOP_DISPLAY_SHELF_ITEMS+i]=64;
        s_vend_row=0;
        assert(shop_vender_menu_tick(16,0)==1);
        assert(w[SHOP_DISPLAY_SUPPRESS_FLAGS]==0 && w[SAVE_BANK_FIELD_DISPLAY_GRID]==UINT32_MAX);
        assert(save_work_item_count(0)==before+n+1);
        for(int i=0;i<n;i++) assert(w[SHOP_DISPLAY_SHELF_ITEMS+i]==UINT32_MAX);
    }
}
