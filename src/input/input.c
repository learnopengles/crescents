#include "input/input.h"
#include "core/assert.h"
#include "core/math.h"

#include <math.h>

#define STICK_RADIUS_CSS_PX 70.0f
#define WALK_WIDTH_CSS_PX   320.0f
#define WALK_HEIGHT_CSS_PX  380.0f
#define PINCH_MIN_CSS_PX    16.0f
#define LOOK_RAD_PER_CSS_PX 0.0025f
#define KEY_TURN_RAD_PER_S  (0.5f * PI_F32)

static void touch_down(input_state_t *s, const input_event_t *ev, f32 width, f32 height, f32 dpi) {
    input_touch_t touch = { .active = true, .id = ev->id, .start_x = ev->x, .start_y = ev->y,
                            .x = ev->x, .y = ev->y };
    bool corner = ev->x < fminf(0.5f * width, WALK_WIDTH_CSS_PX * dpi) &&
                  ev->y > height - fminf(0.5f * height, WALK_HEIGHT_CSS_PX * dpi);
    if (corner && !s->move_touch.active) {
        s->move_touch = touch;
        return;
    }
    if (corner && !s->free_touch[0].active && !s->free_touch[1].active) {
        s->free_touch[0] = s->move_touch;
        s->move_touch.active = false;
    }
    for (u32 i = 0; i < 2; i++) {
        if (!s->free_touch[i].active) {
            s->free_touch[i] = touch;
            return;
        }
    }
}

static void touch_move(input_state_t *s, const input_event_t *ev, f32 width, f32 height, f32 dpi) {
    if (s->move_touch.active && s->move_touch.id == ev->id) {
        s->move_touch.x = ev->x;
        s->move_touch.y = ev->y;
        return;
    }
    for (u32 i = 0; i < 2; i++) {
        input_touch_t *touch = &s->free_touch[i];
        if (!touch->active || touch->id != ev->id)
            continue;
        const input_touch_t *other = &s->free_touch[1 - i];
        if (other->active) {
            f32 min_px = PINCH_MIN_CSS_PX * dpi;
            f32 old_px = hypotf(touch->x - other->x, touch->y - other->y);
            f32 new_px = hypotf(ev->x - other->x, ev->y - other->y);
            if (old_px >= min_px && new_px >= min_px && new_px != old_px) {
                /* Compose the ratios in double so opposite changes cancel
                   when both fingers translate by the same amount. */
                s->zoom = (s->zoom == 0.0 ? 1.0 : s->zoom) * ((f64)new_px / old_px);
                s->zoom_x = width > 0.0f ? (ev->x + other->x) / width - 1.0f : 0.0f;
                s->zoom_y = height > 0.0f ? 1.0f - (ev->y + other->y) / height : 0.0f;
            }
        } else {
            s->look_dx += ev->x - touch->x;
            s->look_dy += ev->y - touch->y;
        }
        touch->x = ev->x;
        touch->y = ev->y;
        return;
    }
}

static void touch_up(input_state_t *s, const input_event_t *ev) {
    if (s->move_touch.active && s->move_touch.id == ev->id)
        s->move_touch.active = false;
    for (u32 i = 0; i < 2; i++) {
        if (s->free_touch[i].active && s->free_touch[i].id == ev->id)
            s->free_touch[i].active = false;
    }
}

/* Count the held interval even when a press and release fall between draws. */
static void advance_look_keys(input_state_t *s, f64 now_s) {
    f32 turn = (f32)(now_s - s->key_time_s) * KEY_TURN_RAD_PER_S;
    s->key_yaw += turn * (s->keys_down[INPUT_KEY_LOOK_LEFT] - s->keys_down[INPUT_KEY_LOOK_RIGHT]);
    s->key_pitch += turn * (s->keys_down[INPUT_KEY_LOOK_UP] - s->keys_down[INPUT_KEY_LOOK_DOWN]);
    s->key_time_s = now_s;
}

void input_apply(input_state_t *s, const input_event_t *ev, f32 fb_width, f32 fb_height, f32 dpi_scale) {
    ASSERT(s != NULL && ev != NULL);
    switch (ev->kind) {
    case INPUT_EVENT_KEY_DOWN:
    case INPUT_EVENT_KEY_UP:
        if (ev->key >= INPUT_KEY_LOOK_LEFT && ev->key <= INPUT_KEY_LOOK_DOWN)
            advance_look_keys(s, ev->time_s);
        if (ev->key > INPUT_KEY_NONE && ev->key < INPUT_KEY_COUNT)
            s->keys_down[ev->key] = ev->kind == INPUT_EVENT_KEY_DOWN;
        break;
    case INPUT_EVENT_POINTER_LOOK:
        s->look_dx += ev->x;
        s->look_dy += ev->y;
        break;
    case INPUT_EVENT_TOUCH_DOWN:
        touch_down(s, ev, fb_width, fb_height, dpi_scale);
        break;
    case INPUT_EVENT_TOUCH_MOVE:
        touch_move(s, ev, fb_width, fb_height, dpi_scale);
        break;
    case INPUT_EVENT_TOUCH_UP:
        touch_up(s, ev);
        break;
    case INPUT_EVENT_FOCUS_LOST:
        *s = (input_state_t){0};
        break;
    case INPUT_EVENT_NONE:
    default:
        break;
    }
}

input_frame_t input_take_frame(input_state_t *s, f32 dpi_scale, f32 fov_scale, f64 now_s) {
    ASSERT(s != NULL);
    ASSERT(dpi_scale > 0.0f);
    f32 stick_radius_px = STICK_RADIUS_CSS_PX * dpi_scale;
    input_frame_t f = { 0 };
    f.move_x = s->keys_down[INPUT_KEY_RIGHT] - s->keys_down[INPUT_KEY_LEFT];
    f.move_y = s->keys_down[INPUT_KEY_FORWARD] - s->keys_down[INPUT_KEY_BACK];
    if (s->move_touch.active) {
        f.move_x += (s->move_touch.x - s->move_touch.start_x) / stick_radius_px;
        f.move_y -= (s->move_touch.y - s->move_touch.start_y) / stick_radius_px;
    }
    /* Diagonals and a stick pushed past its radius must not exceed full speed. */
    f32 len = sqrtf(f.move_x * f.move_x + f.move_y * f.move_y);
    if (len > 1.0f) {
        f.move_x /= len;
        f.move_y /= len;
    }
    f32 look = LOOK_RAD_PER_CSS_PX / dpi_scale * fov_scale;
    advance_look_keys(s, now_s);
    f.turn_yaw = -s->look_dx * look + s->key_yaw * fov_scale;
    f.turn_pitch = -s->look_dy * look + s->key_pitch * fov_scale;
    s->key_yaw = s->key_pitch = 0.0f;
    f.run      = s->keys_down[INPUT_KEY_RUN];
    s->look_dx = 0.0f;
    s->look_dy = 0.0f;
    f.zoom     = s->zoom == 0.0 ? 1.0f : (f32)s->zoom;
    if (f.zoom != 1.0f) {
        f.zoom_x = s->zoom_x;
        f.zoom_y = s->zoom_y;
    }
    s->zoom    = 0.0;
    return f;
}
