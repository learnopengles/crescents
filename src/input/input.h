#ifndef ECLIPSE_INPUT_INPUT_H
#define ECLIPSE_INPUT_INPUT_H

#include "core/types.h"

/* Device-agnostic input. The platform layer translates browser events into
   input_event_t; input_take_frame() folds them into one per-frame intent. */

typedef enum {
    INPUT_KEY_NONE = 0,
    INPUT_KEY_FORWARD,
    INPUT_KEY_BACK,
    INPUT_KEY_LEFT,
    INPUT_KEY_RIGHT,
    INPUT_KEY_LOOK_LEFT,
    INPUT_KEY_LOOK_RIGHT,
    INPUT_KEY_LOOK_UP,
    INPUT_KEY_LOOK_DOWN,
    INPUT_KEY_RUN,
    INPUT_KEY_COUNT,
} input_key_t;

typedef enum {
    INPUT_EVENT_NONE = 0,
    INPUT_EVENT_KEY_DOWN,
    INPUT_EVENT_KEY_UP,
    INPUT_EVENT_POINTER_LOOK, /* dx, dy: mouse motion while looking, framebuffer px */
    INPUT_EVENT_TOUCH_DOWN,   /* id, x, y in framebuffer pixels */
    INPUT_EVENT_TOUCH_MOVE,
    INPUT_EVENT_TOUCH_UP,
    INPUT_EVENT_FOCUS_LOST, /* releases every held key and touch */
} input_event_kind_t;

typedef struct {
    input_event_kind_t kind;
    input_key_t        key;
    f64                time_s; /* monotonic time of a key event */
    u64                id;
    f32                x, y;
} input_event_t;

/* One frame of intent. move is in [-1, 1] per axis (x: right, y: forward);
   turns are in radians for this frame (positive yaw left, pitch up).
   zoom is the pinch magnification (1 when unchanged). Its anchor is the
   midpoint of the last zoom change in screen coordinates (-1..1, y up). */
typedef struct {
    f32  move_x, move_y;
    f32  turn_yaw, turn_pitch;
    f32  zoom, zoom_x, zoom_y;
    bool run;
} input_frame_t;

typedef struct {
    bool active;
    u64  id;
    f32  start_x, start_y;
    f32  x, y;
} input_touch_t;

typedef struct {
    bool          keys_down[INPUT_KEY_COUNT];
    input_touch_t move_touch;     /* began in the walk corner */
    input_touch_t free_touch[2];  /* one to look, two to pinch */
    f32           look_dx, look_dy;
    f64           zoom;           /* zero until a pinch ratio is recorded */
    f32           zoom_x, zoom_y;
    f64           key_time_s;
    f32           key_yaw, key_pitch; /* unzoomed radians since the last draw */
} input_state_t;

void input_apply(input_state_t *s, const input_event_t *ev, f32 fb_width, f32 fb_height, f32 dpi_scale);
/* Returns this frame's intent and clears the accumulated look motion and zoom.
   fov_scale is the current field of view divided by the unzoomed field of view. */
input_frame_t input_take_frame(input_state_t *s, f32 dpi_scale, f32 fov_scale, f64 now_s);

#endif
