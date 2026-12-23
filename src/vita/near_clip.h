#pragma once
#include <stdint.h>
#include <string.h>
#include <vita2d.h>

/* Vita3K clamps negative viewport depth instead of clipping it. Clip
 * against z+w>=0 in the GPU projection before perspective division.
 * The native far and XY clip planes remain active. */
typedef struct {
    float x, y, z;
    union { struct { float u, v; }; uint32_t color; };
} clip_vertex;

_Static_assert(sizeof(clip_vertex) == sizeof(vita2d_texture_vertex), "texture layout");
_Static_assert(sizeof(vita2d_color_vertex) == 4*sizeof(float), "colour layout");

static inline float near_distance(const float *plane, const void *source)
{
    float p[3];
    memcpy(p, source, sizeof p);
    return p[0]*plane[0] + p[1]*plane[1] + p[2]*plane[2] + plane[3];
}

static inline clip_vertex near_intersect(clip_vertex a, clip_vertex b,
                                         float da, float db, int colored)
{
    /* Always interpolate from inside to outside so both triangles sharing
     * an edge compute the same point even with opposite winding. */
    if (da < 0) {
        clip_vertex tmp = a; a = b; b = tmp;
        float d = da; da = db; db = d;
    }
    float t = da / (da - db);
    clip_vertex p = {0};
    p.x = a.x + t*(b.x-a.x);
    p.y = a.y + t*(b.y-a.y);
    p.z = a.z + t*(b.z-a.z);
    if (colored) {
        for (int i=0; i<32; i+=8) {
            float x = (a.color >> i) & 255u, y = (b.color >> i) & 255u;
            p.color |= (uint32_t)(x + t*(y-x) + .5f) << i;
        }
    } else {
        p.u = a.u + t*(b.u-a.u);
        p.v = a.v + t*(b.v-a.v);
    }
    return p;
}

static inline int near_triangle(const clip_vertex in[3], const float d[3],
                                int colored, clip_vertex out[4])
{
    int count = 0;
    for (int i=0, j=2; i<3; j=i++) {
        if ((d[j] > 0 && d[i] < 0) || (d[j] < 0 && d[i] > 0))
            out[count++] = near_intersect(in[j], in[i], d[j], d[i], colored);
        if (d[i] >= 0) out[count++] = in[i];
    }
    return count;
}

static inline int near_submit(SceGxmContext *ctx, const void *vertices, const uint16_t *idx,
                              unsigned count, int strip)
{
    if (sceGxmSetVertexStream(ctx, 0, vertices)<0) return -1;
    return sceGxmDraw(ctx, strip ? SCE_GXM_PRIMITIVE_TRIANGLE_STRIP : SCE_GXM_PRIMITIVE_TRIANGLES,
                      SCE_GXM_INDEX_FORMAT_U16, idx, count);
}

static inline int near_draw(SceGxmContext *ctx, const float *wvp, const void *vertices,
                            unsigned vertex_count, const uint16_t *idx, unsigned count,
                            int strip, int colored)
{
    if (count < 3 || !vertex_count) return 0;
    const unsigned stride = colored ? sizeof(vita2d_color_vertex) : sizeof(vita2d_texture_vertex);
    const uint8_t *base = vertices;
    float plane[4];
    for (int r=0; r<4; ++r) plane[r] = wvp[4*r+2]+wvp[4*r+3];
    unsigned inside = 0;
    for (unsigned i=0; i<vertex_count; ++i)
        inside += near_distance(plane,base+i*stride) >= 0;
    if (!inside) return 0;
    if (inside == vertex_count) return near_submit(ctx,vertices,idx,count,strip);

    /* Only intersecting meshes take this path. Batch consecutive triangles
     * into small blocks and allocate GPU memory for emitted vertices only. */
    uint8_t scratch[96*sizeof(clip_vertex)];
    unsigned used = 0;
    for (unsigned i=0; i+2<count; i+=strip ? 1 : 3) {
        float dist[3];
        clip_vertex tri[3] = {0}, poly[4];
        for (int k=0; k<3; ++k) {
            unsigned index = idx[i + (strip && (i&1) && k<2 ? 1-k : k)];
            if (index >= vertex_count) return -1;
            const void *p = base+index*stride;
            memcpy(&tri[k],p,stride);
            dist[k] = near_distance(plane,p);
        }
        int n = near_triangle(tri,dist,colored,poly);
        for (int j=2; j<n; ++j) {
            memcpy(scratch+(used++)*stride,&poly[0],stride);
            memcpy(scratch+(used++)*stride,&poly[j-1],stride);
            memcpy(scratch+(used++)*stride,&poly[j],stride);
        }
        if (used && (used > 90 || i+(strip ? 1 : 3)+2 >= count)) {
            void *data = vita2d_pool_memalign(used*stride,16);
            if (!data) return -1;
            memcpy(data,scratch,used*stride);
            if (near_submit(ctx,data,vita2d_get_linear_indices(),used,0)<0) return -1;
            used = 0;
        }
    }
    return 0;
}
