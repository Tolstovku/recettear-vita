/* Merged crossing draw: planned commit (vertices not yet written, chunk
 * poisoned) against the stock prepared commit, over random meshes, cameras,
 * bases, pending linear/non-linear batches and tight capacities. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stddef.h>
#include "draw_batch.h"
#include "surface_prep.h"
#define NEAR_SUBMIT_TRIM_ALLOC(b) malloc(b)
#define NEAR_SUBMIT_TRIM_SUBMIT(c,v,i,n) (0)
#include "near_plan_batch.h"
#define VC 1024
#define IC 3072
static uint32_t rs=0x9e3779b9u; static uint32_t r32(void){rs^=rs<<13;rs^=rs>>17;rs^=rs<<5;return rs;}
static float rf(float a,float b){return a+(b-a)*((r32()&0xffffff)/16777215.f);}
typedef struct {surface_vertex v[VC]; uint16_t i[IC];} chunk;
static near_jobs_cache cache;
static void setup(draw_batch *b,chunk *c,const draw_batch_key *k,int mode,unsigned base,unsigned ni,unsigned vcap,unsigned icap,const uint16_t *src)
{
    memset(b,0,sizeof *b); b->vertices=c->v; b->indices=c->i; b->vertex_bytes=sizeof(surface_vertex);
    b->chunk_vertex_cap=vcap; b->chunk_index_cap=icap;
    if (mode) { b->active=1; b->key=*k; b->vertex_count=base; b->index_count=ni; b->pending_draws=1;
        if (mode==2) b->linear=1;
#if defined(VITA_BATCH_INDEX_TRIM) && VITA_BATCH_INDEX_TRIM
        if (mode==3) { b->source_backed=1; b->source_indices=src; b->source_vertex_count=base; b->source_index_count=ni; }
#else
        (void)src;
#endif
    }
}
int main(void)
{
    static chunk A,B; static mesh_vertex mv[300]; static struct {float x,y,z,u,v;} uv[300];
    int rcs[5]={0},cross=0,bad=0;
    for (int t=0;t<20000;t++) {
        int n=3+r32()%297, ni=3*(1+r32()%200);
        for (int i=0;i<n;i++){memset(&mv[i],0,sizeof mv[i]);mv[i].x=rf(-20,20);mv[i].y=rf(-20,20);mv[i].z=rf(-20,20);mv[i].diffuse=r32();uv[i].u=rf(0,4);uv[i].v=rf(0,4);}
        uint16_t idx[600]; for(int i=0;i<ni;i++) idx[i]=r32()%n;
        float wvp[16],world[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}; for(int i=0;i<16;i++) wvp[i]=rf(-2,2);
        if (t%5==0) wvp[14]+=60; if (t%5==1) wvp[14]-=60;
        surface_prep_in in; memset(&in,0,sizeof in); in.wvp=wvp; in.world=world; in.vertices=mv; in.uv=&uv[0].u; in.uv_stride=sizeof uv[0]; in.count=n; in.alpha=1; in.fog_enabled=t&1; in.inv=1;
        in.fog.argb=r32();
        surface_prep_in part; memset(&part,0,sizeof part); part.wvp=wvp; part.vertices=mv; part.count=n;
        near_jobs_plan np; if(!near_jobs_plan_build(&cache,&np,&part,mv,0,(uint32_t)t)) return puts("plan"),1;
        if (np.in) return puts("plan keeps a partial input"),1;
        draw_batch_key k; memset(&k,0,sizeof k); k.cull=1;
        int mode=r32()%4; unsigned base=mode?3*(1+r32()%40):0, bi=base;
        unsigned vcap=(t%7==0)?base+n+r32()%20:VC, icap=(t%11==0)?bi+r32()%ni:IC;
        if(icap<bi)icap=bi;
        uint16_t src[128]; for(unsigned i=0;i<bi;i++) src[i]=r32()%base;
        memset(&A,0xEE,sizeof A); for(unsigned i=0;i<bi;i++)A.i[i]=src[i]; for(unsigned i=0;i<base;i++)A.v[i].p[0]=(float)i; memcpy(&B,&A,sizeof A);
        draw_batch a,b; setup(&a,&A,&k,mode,base,bi,vcap,icap,src); setup(&b,&B,&k,mode,base,bi,vcap,icap,src);
        surface_prep(&in,A.v+base);
        int ra=draw_batch_commit_clipped_prepared(&a,&k,A.v+base,idx,n,ni);
        int rb=draw_batch_commit_clipped_planned(&b,&k,&np,&in,idx,n,ni);
        for (int i=0;i<n;i++) { unsigned char *q=(unsigned char*)&B.v[base+i]; for(size_t z=0;z<sizeof(surface_vertex);z++) if(q[z]!=0xEE) return puts("staged range written by the main thread"),1; }

        surface_prep(&in,B.v+base);           /* the worker finishes afterwards */
        a.vertices=b.vertices=NULL; a.indices=b.indices=NULL;
        if (ra!=rb || memcmp(&A,&B,sizeof A) || memcmp(&a,&b,sizeof a)) { printf("MISMATCH t=%d rc %d/%d\n",t,ra,rb); return 1; }
        rcs[ra<0?4:ra]++; cross+=np.inside&&np.inside<n;
        /* known-bad 1: the partial classification input must be refused, not dereferenced */
        if (draw_batch_commit_clipped_planned(&b,&k,&np,&part,idx,n,ni)!=-1) return puts("partial input accepted"),1;
        /* known-bad 2: one wrong mask bit must change the stream */
        if (ra==1 && mode==0 && !(t%7==0||t%11==0)) {
            near_jobs_plan w=np; w.mask[idx[0]>>5]^=1u<<(idx[0]&31);
            memset(&B,0xEE,sizeof B); setup(&b,&B,&k,0,0,0,vcap,icap,src);
            draw_batch_commit_clipped_planned(&b,&k,&w,&in,idx,n,ni); surface_prep(&in,B.v);
            bad+=memcmp(&A,&B,sizeof A)!=0;
        }
    }
    if (!rcs[1]||!rcs[2]||!rcs[3]||!bad||!cross) return puts("coverage"),1;
    printf("test_plan_batch: OK committed=%d spilled=%d empty=%d invalid=%d crossing=%d wrong-mask detected=%d\n",rcs[1],rcs[2],rcs[3],rcs[4],cross,bad);
    return 0;
}
