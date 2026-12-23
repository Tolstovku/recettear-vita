#ifndef OPENRECET_VITA_STEP_FAST_H
#define OPENRECET_VITA_STEP_FAST_H
/* VITA_STEP_FAST: a cheap proof that the short level wall
 * feelers of an actor hit nothing, so the mapcol_ray() calls can be left out.
 * It answers from the live state on every call: nothing about an actor,
 * object, mover or record is remembered.  Main thread only. */

/* 1 = every mapcol_ray(px, py, pz, dx, 0.0f, dz, ...) with |dx| and |dz| at
 * most `reach` returns 0 (and so writes nothing); 0 = not proven, ask it. */
int vsf_level_rays_miss(float px, float py, float pz, float reach);

/* The stage loader changed the collision slots: all emptied / one built. */
void vsf_slots_cleared(void);
void vsf_slot_built(int slot);
#endif
