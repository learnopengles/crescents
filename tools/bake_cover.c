/* Run the cover ray search with the page's Wasm arithmetic. */
#include "world/tree.h"
#include <stdio.h>

void garden_bake_cover(const tree_t *tree, arena_t *arena);

static _Alignas(64) u8 backing[TREE_ARENA_BYTES];

int main(void) {
    tree_t tree;
    arena_t arena;
    arena_init(&arena, backing, sizeof backing);
    tree_build(&tree, &arena);
    garden_bake_cover(&tree, &arena);
    return ferror(stdout) != 0;
}
