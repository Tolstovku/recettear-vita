/* stages.h — deterministic synthetic stages for map collision tests. */
#ifndef MAPCOL_STAGES_H
#define MAPCOL_STAGES_H
#include "stage_gen.h"

uint64_t stages_splitmix64(uint64_t *s);
float stages_rand01(uint64_t *s);

/* Feature stage: floor/wall/slopes/all types 0..16/degenerate/NaN/overlaps. */
int stages_build_feature(sg_mesh_t *m, int target_faces, uint64_t seed);
/* Dense dungeon crowd stage: tiled floor plus walls/obstacles/slopes. */
int stages_build_crowd(sg_mesh_t *m, int target_faces, uint64_t seed);
/* Different smaller stage for the mid-test rebuild of a slot. */
int stages_build_rebuild(sg_mesh_t *m, int target_faces, uint64_t seed);
/* Small stage with an infinite vertex: index build must fall back to scan. */
int stages_build_inf(sg_mesh_t *m, uint64_t seed);
/* Wide-extent stage: tiny triangles sit inside single 64-cell index cells. */
int stages_build_wide(sg_mesh_t *m, uint64_t seed);
#endif
