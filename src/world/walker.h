#ifndef ECLIPSE_WORLD_WALKER_H
#define ECLIPSE_WORLD_WALKER_H

#include "core/math.h"
#include "core/types.h"

#define WALKER_EYE_HEIGHT_M    1.65f
#define WALKER_RADIUS_M        0.25f
#define WALKER_EDGE_MARGIN_M   0.35f
#define WALKER_WALK_SPEED_M_S  1.4f
#define WALKER_RUN_SPEED_M_S   3.2f
#define WALKER_MAX_PITCH_RAD   1.553343f /* 89 degrees */

typedef struct {
    f32 x, z; /* feet position on the slab */
    f64 yaw;  /* radians; 0 looks along -Z, positive turns left */
    f64 pitch;
} walker_t;

typedef struct {
    f32  move_x, move_y;       /* [-1, 1]: strafe right, walk forward */
    f32  turn_yaw, turn_pitch; /* radians this step; positive = left, up */
    bool run;
} walker_input_t;

void  walker_init(walker_t *w);
void  walker_step(walker_t *w, const walker_input_t *in, f32 dt_s);
/* Puts the walker at a pose, kept within the same limits as walking. */
void  walker_place(walker_t *w, f32 x, f32 z, f64 yaw, f64 pitch);
fvec3 walker_eye(const walker_t *w);
/* Preserve a unit direction's camera-space position as it moves in the world.
   Updates yaw/pitch to the nearest pitch solution; leaves both unchanged if
   no solution exists within WALKER_MAX_PITCH_RAD. */
void walker_follow_direction(f64 *yaw, f64 *pitch, fvec3 old_dir, fvec3 new_dir);

#endif
