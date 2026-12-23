#include <stdlib.h>
#include "rng.h"
#include "save_work.h"
#include "save_bank.h"
#include "scene.h"

static uint64_t state_hash(const void *src,size_t n)
{
    const unsigned char *p=src;
    uint64_t h=14695981039346656037ull;
    for(size_t i=0;i<n;i++) h=(h^p[i])*1099511628211ull;
    return h;
}
static void transition(int key,int tick,uint64_t extra)
{
    if(!getenv("STATE_TRACE")) return;
    printf("step %d %d %d %u %lu %llx %llx\n",key,tick,g_scene_state,g_rng_seed,
           rng_call_count(),(unsigned long long)state_hash(save_work_bank_at(0),SAVE_BANK_STRIDE_BYTES),
           (unsigned long long)extra);
}
