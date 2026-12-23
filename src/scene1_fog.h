#ifndef OPENRECET_SCENE1_FOG_H
#define OPENRECET_SCENE1_FOG_H

#include <stdint.h>

#include "tables_stage.h"

typedef struct {
    float start, end;
    uint32_t argb;
    int enabled;
} scene1_fog_values;

/* The reference uses linear vertex fog with the stage's eye-depth range.
 * The override and study switch suppress it without changing the preset. */
static inline scene1_fog_values scene1_fog_from_stage(const stage_record_t *stage,
                                                      int override, int study_enabled)
{
    if (!stage) return (scene1_fog_values){0};
    return (scene1_fog_values){
        .start = stage->fog[0],
        .end = stage->fog[1],
        .argb = UINT32_C(0xff000000) |
                ((uint32_t)(stage->fogcolor[0] & 255) << 16) |
                ((uint32_t)(stage->fogcolor[1] & 255) << 8) |
                (uint32_t)(stage->fogcolor[2] & 255),
        .enabled = stage->fog[0] != 0.0f && override != 1 && study_enabled
    };
}

#endif
