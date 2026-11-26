#ifndef ECLIPSE_GRAPHICS_SHADOW_H
#define ECLIPSE_GRAPHICS_SHADOW_H

#include "core/types.h"
#include "graphics/gfx.h"

/* The ground and bench seat each have a texture named history that holds
   the accumulated shadow. Red counts all casters and green counts the tree
   alone. Multiply either channel by shadow_history_scale() to get the
   occluded fraction. The renderer projects the tree for every sun sample.
   It uses the first sample to approximate the garden for the whole frame.

   Wind averages fractions. Calm playback periodically halves the old counts.
   Moving either slider by hand replaces the accumulated shadow when sunlight
   returns. At rest, casting stops after 1024 fresh samples. Phone quality
   can reuse a mask of the garden at rest during wind or playback. */

#define SHADOW_MIN_K          2u   /* sun samples per frame, the full level's governor range */
#define SHADOW_MAX_K          16u  /* also the most of any level */
#define SHADOW_PHONE_MAX_K    2u   /* the phone level's most (it starts from 1) */

/* Runs this frame's shadow pass, or skips it. wind: x time, y strength. */
void shadow_update(const gfx_frame_t *frame, const f32 wind[4]);
void shadow_shutdown(void);
/* Fresh samples cast since entering or restarting static mode; 0 in motion. */
u32 shadow_static_samples(void);
/* Converts either channel to an occluded fraction after shadow_update. */
f32 shadow_history_scale(void);

#endif
