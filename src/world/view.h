#ifndef ECLIPSE_WORLD_VIEW_H
#define ECLIPSE_WORLD_VIEW_H

#include "core/math.h"
#include "core/types.h"

/* The title's view of the whole diorama, and the flight from it down to the
   walker. The title is a near-isometric view faked with a long lens: from
   VIEW_TITLE_DISTANCE_M away, looking down the isometric angle from the
   path's corner (-x, +z), the tree at the back. */
#define VIEW_TITLE_YAW_RAD    (-0.78539816f) /* 45 degrees to the slab's sides */
#define VIEW_TITLE_PITCH_RAD  (-0.61547971f) /* atan(1 / sqrt 2), 35.26 degrees down */
#define VIEW_TITLE_DISTANCE_M 80.0f
#define VIEW_TITLE_MARGIN     0.12f /* the share of each half of the frame left clear */
#define VIEW_FLIGHT_S         2.8f

typedef struct {
    fvec3 eye;
    f32   yaw, pitch; /* as the walker's */
    f32   fov_y_rad;
} view_pose_t;

/* The title view for a frame of this aspect (width over height): the slab,
   its sides and everything on it, the tree's crown too, centred and inside
   the frame with VIEW_TITLE_MARGIN to spare on every side. */
view_pose_t view_title(f32 aspect);

/* The flight from the title view to `to`, at t in [0, 1] of its time (eased
   here, at rest at both ends). Each end looks at a pivot: the title's at its
   distance, to's the point of its line of sight nearest the title's. The
   pivot moves straight, the direction turns by yaw and pitch, and the
   distance and tan(fov / 2) change geometrically, so what stands at the
   pivot grows steadily on screen, with no dolly-zoom. */
view_pose_t view_flight(f32 aspect, const view_pose_t *to, f32 t);

#endif
