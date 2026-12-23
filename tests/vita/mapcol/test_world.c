/* test_world.c — definitions of the shared external state map_collision.c reads. */
#include "test_api.h"

floor_room_t g_floor_rooms[FLOOR_GRID_CELLS];
int32_t g_floor_c148;
stage_palette_t g_stage_palette_house;
stage_palette_t *g_stage_palette = &g_stage_palette_house;
