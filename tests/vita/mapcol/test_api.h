/* test_api.h — the two separately linked copies of map_collision.c. */
#ifndef MAPCOL_TEST_API_H
#define MAPCOL_TEST_API_H
#include "map_collision.h"
#include "floor_layout.h"
#include "stage_palette.h"

extern mapcol_slot_t old_g_mapcol_slot[MAPCOL_SLOTS];
extern mapcol_objs_t old_g_mapcol_objs;
extern mapcol_movers_t old_g_mapcol_movers;
extern int32_t old_g_mapcol_wall_pass;
void old_mapcol_clear_all(void);
int old_mapcol_load_x(int slot, const void *text, size_t len, int large_pad);
int old_mapcol_ground(float x, float y, float z, mapcol_hit_t *out);
int old_mapcol_ray(float px, float py, float pz, float dx, float dy, float dz,
                   float *frac, mapcol_hit_t *out);
int32_t old_mapcol_maptype(void);

extern mapcol_slot_t new_g_mapcol_slot[MAPCOL_SLOTS];
extern mapcol_objs_t new_g_mapcol_objs;
extern mapcol_movers_t new_g_mapcol_movers;
extern int32_t new_g_mapcol_wall_pass;
void new_mapcol_clear_all(void);
int new_mapcol_load_x(int slot, const void *text, size_t len, int large_pad);
int new_mapcol_ground(float x, float y, float z, mapcol_hit_t *out);
int new_mapcol_ray(float px, float py, float pz, float dx, float dy, float dz,
                   float *frac, mapcol_hit_t *out);
int32_t new_mapcol_maptype(void);

#endif
