#pragma once
#include <stdint.h>
int attract_start(const char *name, int32_t volume);
void attract_stop(void);
int attract_active(void);
int attract_update(int32_t volume);
void attract_draw(void);
