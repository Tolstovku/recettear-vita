#pragma once
#include <stdint.h>
int vita_room_shader_init(void);
void vita_room_shader_finish(void);
#ifdef VITA_PERSISTENT_GEOMETRY
void vita_room_geometry_finish(void);
#endif
int vita_draw_room(int nolight, int nolight_s);
#if defined(VITA_PREP_OVERLAP) && VITA_PREP_OVERLAP
int vita_room_prepare(int nolight, int nolight_s, unsigned frame);
void vita_room_prep_clear(void);
void vita_room_prep_shutdown(void);
#endif
void vita_screen_particles(void);
struct IDirect3DDevice8;
void vita_room_load_actors(struct IDirect3DDevice8 *dev);
void vita_room_drop_actors(void);
int vita_room_party_count(void);
int vita_room_stock_count(void);
struct room_stats {
    int active, in_view, drawn, missing, models, sky, sky_candidate, model_status;
    int sampler_errors, missing_textures, skipped_lights, draw_errors, failed_slot;
    int shadow_draws, prepass_draws;
    int effect_draws, effect_errors, effect_gradients;
    int material_draws[4];
    unsigned surface_bytes, surface_pages;
    int object_visible, object_drawn, object_missing, object_culled;
    /* Cull/skip-state verification: pass-1 culled object submit steps
     * that still inherited material state, and how many changed it. */
    int object_cull_state_updates, object_cull_state_changes;
    unsigned object_types, object_missing_types;
    int street_candidates, street_drawn, customer_candidates, customers_drawn;
#ifdef VITA_OPAQUE_HSR
    /* Per-frame coverage of draw_surface()/posed model draws:
     * program-bound draw attempts and their source triangles (indices/3). */
    uint32_t opaque_draws, stock_draws;
    uint64_t opaque_triangles, stock_triangles;
#endif
};
const struct room_stats *vita_room_stats(void);
void vita_room_floor_sheets(struct IDirect3DDevice8 *dev, const int32_t *present);
void vita_room_water(struct IDirect3DDevice8 *dev);
int vita_room_water_count(void);
int vita_room_water_loaded(void);
void vita_room_street(struct IDirect3DDevice8 *dev, int disabled);
