#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <turbojpeg.h>

/* Private VJM1 cache. Little-endian offsets are relative to the first
 * image. Each frame decodes independently, so slow ticks can skip ahead. */
typedef struct {
    FILE *file;
    uint32_t count, current, *offset;
    unsigned char *packet;
    tjhandle decoder;
} movie_stream;

static void stream_close(movie_stream *s)
{
    if (s->file) fclose(s->file);
    if (s->decoder) tjDestroy(s->decoder);
    free(s->offset);
    free(s->packet);
    *s=(movie_stream){0};
}

static int stream_open(movie_stream *s, FILE *file)
{
    char tag[4];
    *s=(movie_stream){.file=file,.current=UINT32_MAX};
    if (!file || fread(tag,1,4,file)!=4 || memcmp(tag,"VJM1",4) ||
        fread(&s->count,4,1,file)!=1 || !s->count || s->count>10000) goto fail;
    unsigned n=s->count+1;
    s->offset=malloc(4*n);
    if (!s->offset || fread(s->offset,4,n,file)!=n || s->offset[0]) goto fail;
    uint32_t biggest=0;
    for (unsigned i=1;i<n;i++) {
        if (s->offset[i]<=s->offset[i-1]) goto fail;
        uint32_t size=s->offset[i]-s->offset[i-1];
        if (size>1024*1024) goto fail;
        if (size>biggest) biggest=size;
    }
    if (s->offset[s->count]>INT32_MAX-8-4*n || fseek(file,0,SEEK_END) ||
        ftell(file)!=(long)(8+4*n+s->offset[s->count])) goto fail;
    s->packet=malloc(biggest);
    s->decoder=tjInitDecompress();
    if (s->packet && s->decoder) return 1;
fail:
    stream_close(s);
    return 0;
}

static int stream_frame(movie_stream *s, uint64_t elapsed_us, void *pixels, int pitch)
{
    uint64_t frame=elapsed_us/40000;
    if (frame>=s->count || !pixels || pitch<640*4) return 0;
    unsigned i=(unsigned)frame;
    if (i==s->current) return 1;
    uint32_t size=s->offset[i+1]-s->offset[i];
    int w,h,subsamp,space;
    if (fseek(s->file,8+4*(s->count+1)+s->offset[i],SEEK_SET) ||
        fread(s->packet,1,size,s->file)!=size ||
        tjDecompressHeader3(s->decoder,s->packet,size,&w,&h,&subsamp,&space) ||
        w!=640 || h!=480 ||
        tjDecompress2(s->decoder,s->packet,size,pixels,w,pitch,h,TJPF_RGBA,0)) return 0;
    s->current=i;
    return 1;
}
