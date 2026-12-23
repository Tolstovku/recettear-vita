/* New Game, New Game+ and Survival must not touch the saves that exist.
 * Works in its own temporary folder. */
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "save_bank.h"
#include "save_io.h"
#include "save_work.h"
#include "scene.h"
#include "scene_title.h"
#include "fade.h"
#include "scene_pause.h"
#include "sim.h"
#include "title_continue_picker.h"
#include "game_file.h"

static unsigned char first[SAVE_BANK_STRIDE_BYTES];
static void check_first(void){
    assert(!memcmp(save_bank_at(0),first,sizeof first));
    assert(save_bank_checksum_ok(0));
    assert(save_bank_postgame_eligible(save_bank_dwords_at(0)));
}
int main(void){
    char *dir=enter_temp_dir();
    save_io_set_write_dir(".");
    save_bank_init_all();
    /* GOG 0x49a4d4 compares a word, even if the adjacent word is set. */
    uint8_t *flag = save_arena_base()+0x18;
    unsigned char original[4];
    memcpy(original,flag,sizeof original);
    for(int bit=-1;bit<32;bit++){
        memset(flag,0,4);
        if(bit>=0)flag[bit/8]=(unsigned char)(1u<<(bit%8));
        scene_title_save_t scan;
        scene_title_menu_t menu;
        save_io_scan_for_title_menu(&scan);
        scene_title_menu_init(&scan,&menu);
        int expected=bit>=0 && bit<16;
        assert(scan.hidden_char_unlocked==expected);
        int found=0;
        for(int j=0;j<menu.count;j++)found+=menu.items[j]==SCENE_TITLE_MENU_HIDDEN_CHAR;
        assert(found==expected);
    }
    memcpy(flag,original,sizeof original);
    uint32_t *b=save_bank_dwords_at(0);
    b[SAVE_BANK_FIELD_OCCUPIED]=1;
    b[SAVE_BANK_FIELD_GAME_MODE]=3;
    b[SAVE_BANK_FIELD_GOLD]=812345;
    b[SAVE_BANK_FIELD_ITEM_COUNT]=1;
    b[SAVE_BANK_ITEM_TABLE_DWORD]=0xd49<<6;
    save_bank_stamp_checksum(0);
    memcpy(first,b,sizeof first);
    assert(save_io_write_arena("save.dat","_save.dat"));
    save_work_sync_from_save();
    g_scene_title_anim.continue_mode=0;
    g_scene_state=SCENE_STATE_TITLE;
    fade_reset();
    scene_post_fade_init();
    uint32_t *w=save_work_dwords_at(save_work_active_slot());
    assert(w[SAVE_BANK_FIELD_GOLD]==1000 && !w[SAVE_BANK_FIELD_GAME_MODE]);
    assert(!w[SAVE_BANK_FIELD_ITEM_COUNT] && !save_bank_postgame_eligible(w));
    check_first();
    assert(save_io_commit_slot(-1));
    check_first();
    w[SAVE_BANK_FIELD_OCCUPIED]=1;
    w[SAVE_BANK_FIELD_GOLD]=1379;
    /* Save a synthetic ending through the actual mode 7 picker. */
    w[SAVE_BANK_FIELD_GAME_MODE]=3;
    w[SAVE_BANK_FIELD_CARD_DAY]=36;
    w[SAVE_BANK_FIELD_ITEM_COUNT]=1;
    w[SAVE_BANK_ITEM_TABLE_DWORD]=0xd50<<6;
    w[SAVE_BANK_FIELD_RESUME_MODE]=2;
    g_pause_saved_mode=7;
    g_pause_save_cursor=99;
    g_sim_buttons[0].pressed=0x10;
    pause_save_submenu_update();
    assert(g_pause_save_phase==1);
    g_sim_buttons[0].pressed=0;
    for(int tick=1;tick<60;tick++)pause_save_submenu_update();
    assert(!g_pause_save_phase);
    for(int copy=0;copy<2;copy++){
        save_bank_arena_clear();
        assert(save_io_try_load(copy?"_save.dat":"save.dat",NULL));
        check_first();
        assert(save_bank_checksum_ok(99));
        assert(save_bank_dwords_at(99)[SAVE_BANK_FIELD_GOLD]==1379);
    }
    scene_title_save_t save;
    save_io_scan_for_title_menu(&save);
    scene_title_menu_init(&save,&g_scene_title_menu);
    assert(save.has_any_adv_cleared && save.has_any_adv8_cleared);
    assert(!save_bank_dwords_at(99)[SAVE_BANK_FIELD_RESUME_MODE]);
    for(int path=0;path<3;path++){
        int code=path?SCENE_TITLE_MENU_SURVIVAL:SCENE_TITLE_MENU_NEW_HAS_SAVE;
        scene_title_anim_t *anim=&g_scene_title_anim;
        scene_title_anim_init_fresh(anim);
        int i=0;
        while(i<g_scene_title_menu.count && g_scene_title_menu.items[i]!=code)i++;
        assert(i<g_scene_title_menu.count);
        anim->cursor_pos=i;
        anim->survival_option=path==2;
        anim->submenu_state=1;
        anim->cursor_anim=10;
        anim->menu_folding_out=0;
        title_continue_picker_open(code,99);
        assert(g_title_continue_picker.slot_count==2);
        g_title_continue_picker.cursor=1;
        g_scene_state=SCENE_STATE_TITLE;
        scene_title_sim(anim,&g_scene_title_menu,SCENE_TITLE_INPUT_A,0);
        assert(anim->continue_mode && anim->continue_load_bank==99);
        assert(save_work_dwords_at(0)[SAVE_BANK_FIELD_GOLD]==1379);
        scene_post_fade_init();
        assert(g_scene_state==SCENE_STATE_INGAME);
        assert(w[SAVE_BANK_FIELD_GAME_MODE]==(path?2:1));
        assert(w[SAVE_BANK_FIELD_CARD_DAY]==(path?0:1));
        assert(w[46989]==(path==1));
        check_first();
        assert(save_bank_checksum_ok(99) && save_bank_postgame_eligible(save_bank_dwords_at(99)));
    }
    puts("Mode 7 save, title scan, New Game+ and both Survival options passed");
    puts("New Game preserved slot 001 and True Card through header commit, slot 100 save and both reloads");
    leave_temp_dir(dir);
}
