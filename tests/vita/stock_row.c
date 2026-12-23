#include "scene1_display_menu.c"

void stock_row(uint32_t *bank,int item,int stock)
{
    display_menu_reset();
    s_tab_count[0]=1;
    s_list[0]=item;
    s_list[1]=stock;
    int16_t *daily=(int16_t *)((uint8_t *)bank+GUILD_DAILY_LIMIT_OFF);
    daily[0]=stock;
}
