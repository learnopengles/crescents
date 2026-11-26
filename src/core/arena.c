#include "core/arena.h"
#include "core/assert.h"
#include <string.h>

void arena_init(arena_t *a, void *backing, size_t cap) {
    ASSERT(a != NULL);
    ASSERT(backing != NULL || cap == 0);
    a->base = backing;
    a->cap  = cap;
    a->used = 0;
}

void *arena_alloc(arena_t *a, size_t bytes, size_t align) {
    ASSERT(a != NULL);
    ASSERT(align != 0 && (align & (align - 1)) == 0);
    if (bytes == 0) return NULL;
    ASSERT(a->base != NULL);
    ASSERT(a->used <= a->cap);

    size_t cur = (size_t)(a->base + a->used);
    size_t pad = (align - (cur & (align - 1))) & (align - 1);
    size_t remaining = a->cap - a->used;
    ASSERT_MSG(pad <= remaining && bytes <= remaining - pad, "arena out of space");
    void *p = a->base + a->used + pad;
    a->used += pad + bytes;
    memset(p, 0, bytes);
    return p;
}

size_t arena_remaining(const arena_t *a) {
    ASSERT(a != NULL);
    return a->cap - a->used;
}
