#ifndef ECLIPSE_WORLD_TEST_SCENE_H
#define ECLIPSE_WORLD_TEST_SCENE_H

#include "core/types.h"

/* The pinhole card tests the computed shadow. src/world/props.c builds it on
   request. tests/shadow_reference.c uses the card for the exact calculation
   and Blender export. checkShadow in tools/page_checks.js compares the
   page's shadow with a reference image. */

/* One axis-aligned box. */
typedef struct {
    f32 centre[3];
    f32 size[3]; /* full extents along x, y, z */
} scene_box_t;

/* The pinhole card: a thin horizontal square sheet with square holes. */
#define TEST_CARD_HOLE_COUNT 9
/* Four strips round each of the card's holes. */
#define TEST_SCENE_MAX_BOXES (4 * TEST_CARD_HOLE_COUNT)
typedef struct {
    f32 x, z; /* hole centre, world metres */
    f32 half; /* half the hole's side */
} test_card_hole_t;

typedef struct {
    f32              centre_x, centre_z;
    f32              height;    /* y of the sheet's mid-plane */
    f32              half_size; /* half the sheet's side */
    f32              thickness;
    test_card_hole_t holes[TEST_CARD_HOLE_COUNT];
} test_card_t;

/* The card is placed so that the centre of its shadow, along the sun's central
   direction at mid-eclipse, lands on this ground point (the card does not move;
   its shadow does, as the sun moves): on the path, clear of the canopy's
   shadow, near the walker's starting position. */
#define TEST_CARD_SHADOW_X (-1.5f)
#define TEST_CARD_SHADOW_Z 4.0f

void test_scene_card(test_card_t *out);

/* Fills `out` (capacity TEST_SCENE_MAX_BOXES) and returns the box count.
   Deterministic: the same boxes every call: the card's strips, each of
   which casts. */
u32 test_scene_build(scene_box_t *out, u32 capacity);

#endif
