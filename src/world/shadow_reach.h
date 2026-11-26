#ifndef ECLIPSE_WORLD_SHADOW_REACH_H
#define ECLIPSE_WORLD_SHADOW_REACH_H

#include "world/eclipse.h"

/* Init-only selection. Caster and receiver are world-space AABBs; a flat
   receiver has equal lower/upper y. Callers include mesh/wind extents in
   the caster bounds. All receivers must be clipped to the garden slab. A caller may reuse the
   last hitting ray index between tests of the same sweep, starting at sweep->count. */
bool shadow_sweep_reaches(const eclipse_sun_sweep_t *sweep, const f32 lo[3], const f32 hi[3],
                          const f32 receiver_lo[3], const f32 receiver_hi[3], u32 *recent);

typedef struct {
    f64 axis[3], cos2, margin_per_m;
} shadow_cone_t;

/* Prepare once for a batch of casters. 0 <= angle < pi/2 radians. */
shadow_cone_t shadow_cone(fvec3 sun, f32 angle);
/* Horizontal receiver (equal y bounds). Includes contact at y. Callers
   grow the box for motion and the rectangle for raster jitter. */
bool shadow_cone_reaches(const shadow_cone_t *cone, const f32 lo[3], const f32 hi[3],
                         const f32 receiver_lo[3], const f32 receiver_hi[3]);

/* Compare unit directions since a shadow was drawn. With flat_receiver, the
   limit is horizontal edge motion per metre of caster height. Otherwise it
   is the allowed transverse motion per metre of caster-to-receiver distance
   in the old orthographic map. Zero requires the original direction. */
bool shadow_ray_moved(fvec3 before, fvec3 after, f64 limit, bool flat_receiver);

#endif
