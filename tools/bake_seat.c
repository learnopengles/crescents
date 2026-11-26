/* Run the renderer's seat caster search with the page's Wasm arithmetic. */
#include "app/app.h"
#include <stdio.h>

void gfx_bake_tree_seat(arena_t *scratch);

static _Alignas(64) u8 backing[APP_PERM_ARENA_BYTES];

int main(void) {
    arena_t arena;
    arena_init(&arena, backing, sizeof backing);
    gfx_bake_tree_seat(&arena);
    return ferror(stdout) != 0;
}
