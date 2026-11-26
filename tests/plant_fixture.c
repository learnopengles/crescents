/* Observe the foliage when its set is first closed, before flowers trim it. */
#include "world/garden.h"

void plant_test_capture(const garden_t *g, const garden_set_t *set);

static void capture_set(garden_t *g) {
    const garden_set_t *set = &g->sets[g->set_count];
    garden_set_end(g);
    if (set->kind == GARDEN_KIND_LEAF && set->shrub)
        plant_test_capture(g, set);
}

#define garden_set_end capture_set
#include "../src/world/plants.c"
