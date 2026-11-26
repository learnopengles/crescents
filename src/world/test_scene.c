#include "world/test_scene.h"
#include "world/eclipse.h"
#include "core/assert.h"

static scene_box_t box_at(fvec3 centre, fvec3 size) {
    return (scene_box_t){ .centre = { centre.x, centre.y, centre.z }, .size = { size.x, size.y, size.z } };
}

void test_scene_card(test_card_t *out) {
    /* Fixed debug fixture: placed using the reference place's mid-eclipse sun,
       deliberately independent of the page's current Path. */
    fvec3 f = eclipse_state_from_travel(0.5f).sun_dir;
    *out = (test_card_t){
        .centre_x = TEST_CARD_SHADOW_X + f.x * (2.0f / f.y),
        .centre_z = TEST_CARD_SHADOW_Z + f.z * (2.0f / f.y),
        .height = 2.0f, .half_size = 0.3f, .thickness = 0.00002f,
    };
    const f32 halves[9] = { 0.001f, 0.002f, 0.003f, 0.005f, 0.008f,
                            0.012f, 0.020f, 0.035f, 0.060f };
    for (int z = 0; z < 3; z++) {
        for (int x = 0; x < 3; x++) {
            int i = z * 3 + x;
            out->holes[i] = (test_card_hole_t){ out->centre_x + (x - 1) * 0.2f,
                                               out->centre_z + (z - 1) * 0.2f, halves[i] };
        }
    }
}

u32 test_scene_build(scene_box_t *out, u32 capacity) {
    ASSERT(capacity >= TEST_SCENE_MAX_BOXES);
    u32 n = 0;
    test_card_t card;
    test_scene_card(&card);
    for (int i = 0; i < TEST_CARD_HOLE_COUNT; i++) {
        test_card_hole_t h = card.holes[i];
        /* Two full-depth side strips and two strips between them. */
        for (int side = -1; side <= 1; side += 2) {
            f32 offset = side * (0.1f + h.half) * 0.5f;
            out[n++] = box_at((fvec3){ h.x + offset, card.height, h.z },
                              (fvec3){ 0.1f - h.half, card.thickness, 0.2f });
            out[n++] = box_at((fvec3){ h.x, card.height, h.z + offset },
                              (fvec3){ 2 * h.half, card.thickness, 0.1f - h.half });
        }
    }
    return n;
}
