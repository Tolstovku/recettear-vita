/* Continue puts the guild bag and old equipment back into the inventory. */
#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "scene.c"
#include "tables_item.h"

#include "save_io.h"
#include "scene_pause.h"
#include "sim.h"
#include <stdlib.h>
#include <sys/wait.h>
#include "game_file.h"

static void commit(int mode,int slot)
{
    g_pause_saved_mode=mode;
    g_pause_save_cursor=slot;
    g_sim_buttons[0].pressed=0x10;
    pause_save_submenu_update();
    assert(g_pause_save_phase==1);
    g_sim_buttons[0].pressed=0;
    for(int tick=1;tick<60;tick++) pause_save_submenu_update();
    assert(!g_pause_save_phase);
}

/* Each step runs in its own process, like a new start of the game. */
static void round_trip(const char *action,int level,const char *file)
{
    save_io_set_write_dir(".");
    save_work_set_active_slot(0);
    save_bank_init_all();
    int size=level>=39?35:level>=23?30:level>=16?25:20;
    uint32_t *w=save_work_dwords_at(0);
    if(!strcmp(action,"--pack")){
        save_work_sync_from_save();
        save_bank_init_record(w);
        w[SAVE_BANK_FIELD_OCCUPIED]=1;
        w[SAVE_BANK_FIELD_MERCHANT_LEVEL]=level;
        adv_guild_continue_reset(level);
        assert(adv_guild_bag_size()==size);
        for(int i=0;i<size;i++) adv_guild_bag()[i]=64+i;
        commit(11,0);
        return;
    }
    int slot=!strcmp(action,"--verify");
    assert(slot || !strcmp(action,"--resave"));
    assert(save_io_try_load(file,NULL));
    assert(save_bank_checksum_ok(slot));
    save_work_sync_from_save();
    save_work_load_slot(slot);
    assert(w[SAVE_BANK_FIELD_RESUME_MODE]==1);
    static uint32_t original[SAVE_BANK_STRIDE_DWORDS];
    memcpy(original,save_bank_dwords_at(0),sizeof original);
    g_scene_title_anim.continue_mode=1;
    g_scene_title_menu.count=1;
    g_scene_title_menu.items[0]=SCENE_TITLE_MENU_CONTINUE_ANY;
    g_scene_title_anim.cursor_pos=0;
    scene_post_fade_init();
    assert(g_scene_state==SCENE_STATE_WORLDMAP);
    assert(adv_guild_bag_size()==size);
    assert(w[SAVE_BANK_FIELD_ITEM_COUNT]==(unsigned)size);
    for(int i=0;i<SAVE_BANK_ITEM_TABLE_COUNT;i++)
        assert(w[SAVE_BANK_ITEM_TABLE_DWORD+i]==(i<size?(unsigned)(64+i):UINT32_MAX));
    for(int i=0;i<38;i++){
        assert(adv_guild_bag()[i]==-1);
        assert(w[i<30?0xb75a+i:0xb78e + i-30]==UINT32_MAX);
    }
    if(!slot) commit(11,1);
    assert(!memcmp(original,save_bank_dwords_at(0),sizeof original));
}

static void step(const char *action,int level,const char *file)
{
    fflush(stdout);
    pid_t child=fork();
    assert(child>=0);
    if(!child){ round_trip(action,level,file); _exit(0); }
    int status;
    assert(waitpid(child,&status,0)==child && status==0);
}

static void copy_file(const char *from,const char *to)
{
    static unsigned char data[32*1024*1024];
    FILE *f=fopen(from,"rb");
    assert(f);
    size_t n=fread(data,1,sizeof data,f);
    assert(n && n<sizeof data);
    fclose(f);
    f=fopen(to,"wb");
    assert(f && fwrite(data,1,n,f)==n);
    fclose(f);
}

int main(void)
{
    static unsigned char data[1024*1024];
    size_t n=game_file("data/item.txt",data,sizeof data);
    tables_parse_item(data,n,&g_item);
    assert(g_item.count==571);

    /* A full guild bag survives saving, loading and saving again from either
     * copy of the save file, for every bag size. */
    char *dir=enter_temp_dir();
    const int levels[]={1,16,23,39};
    for(int i=0;i<4;i++) for(int source=0;source<2;source++){
        step("--pack",levels[i],"");
        const char *file=source?"_save.dat":"save.dat";
        copy_file(file,source?"save.dat":"_save.dat");
        step("--resave",levels[i],file);
        step("--verify",levels[i],"save.dat");
        step("--verify",levels[i],"_save.dat");
    }
    leave_temp_dir(dir);

    save_work_set_active_slot(0);
    uint32_t *w=save_work_dwords_at(0);
    /* Exercise the actual Continue dispatch with a valid catalog and
     * make sure it does not mutate the source save in the bank arena. */
    save_bank_init_all();
    save_work_sync_from_save();
    save_bank_init_record(w);
    g_scene_title_anim.continue_mode=1;
    g_scene_title_menu.count=1;
    g_scene_title_menu.items[0]=SCENE_TITLE_MENU_CONTINUE_ANY;
    g_scene_title_anim.cursor_pos=0;
    w[0x2dd68/4]=(1u<<6)|5;
    w[0x2de38/4+7]=(101u<<6)|7;
    w[0x2ceb4/4]=0x7fffffff;
    w[0x2ceb4/4+5]=1234;
    w[SAVE_BANK_ITEM_TABLE_DWORD+19999]=0x7fffffff;
    w[SAVE_BANK_FIELD_ITEM_COUNT]=1;
    static uint32_t original[SAVE_BANK_STRIDE_DWORDS];
    memcpy(original,w,sizeof original);
    memcpy(save_bank_dwords_at(0),w,sizeof original);
    scene_post_fade_init();
    assert(w[0x2dd68/4]==UINT32_MAX && w[0x2de38/4+7]==UINT32_MAX);
    assert(w[SAVE_BANK_ITEM_TABLE_DWORD]==((1u<<6)|5));
    assert(w[SAVE_BANK_ITEM_TABLE_DWORD+1]==((101u<<6)|7));
    assert(w[SAVE_BANK_ITEM_TABLE_DWORD+19999]==UINT32_MAX);
    assert(w[SAVE_BANK_FIELD_ITEM_COUNT]==2);
    assert(w[0x2ceb4/4]==96 && w[0x2ceb4/4+5]==96);
    assert(!memcmp(original,save_bank_dwords_at(0),sizeof original));
    puts("Guild bag and equipment survive saving and Continue");
}
