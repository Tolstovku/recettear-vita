/* stage_gen.h — synthetic .x generator for the map collision differential tests. */
#ifndef MAPCOL_STAGE_GEN_H
#define MAPCOL_STAGE_GEN_H
#include <stddef.h>
#include <stdint.h>

#define SG_MAX_VERTS 10240u
#define SG_MAX_FACES 4096u
#define SG_MAX_TEXT  (8u * 1024u * 1024u)

typedef struct { float v[3]; } sg_vec3_t;

typedef struct {
    sg_vec3_t *verts;
    int32_t nverts, vcap;
    int32_t *fa, *fb, *fc;
    uint8_t *fmat;
    int32_t nfaces, fcap;
} sg_mesh_t;

void sg_init(sg_mesh_t *m);
void sg_free(sg_mesh_t *m);
int sg_reserve_verts(sg_mesh_t *m, int32_t n);
int sg_reserve_faces(sg_mesh_t *m, int32_t n);
int sg_add_vert(sg_mesh_t *m, float x, float y, float z);
int sg_add_face(sg_mesh_t *m, int32_t a, int32_t b, int32_t c, int mat_type);
/* Serializes into a malloc'd NUL-terminated buffer (size in *len_out). */
char *sg_build_x(const sg_mesh_t *m, size_t *len_out);
#endif
