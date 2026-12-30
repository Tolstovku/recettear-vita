#pragma once
/* The character pictures of the running story script (DAT_0734f9b0). */
#include "sprite.h"
#include "scene1_dialogue.h"

/* Loads every picture the script names.  A name that stands in the script twice
 * is loaded once; both numbers then give the same picture. */
void story_pictures_load(struct IDirect3DDevice8 *dev, const struct ive_program *prog);
void story_pictures_free(void);
/* NULL when it is not loaded: the caller then draws nothing. */
const sprite_t *story_picture(int slot);
/* For a picture that is wanted now but not loaded: tries again a few times.
 * Returns 1 when it was loaded by this call. */
int story_picture_retry(struct IDirect3DDevice8 *dev, const struct ive_program *prog, int slot);
