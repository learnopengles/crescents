#ifndef ECLIPSE_CORE_ARENA_H
#define ECLIPSE_CORE_ARENA_H

#include "core/types.h"

typedef struct {
    u8    *base;
    size_t cap;
    size_t used;
} arena_t;

void  arena_init(arena_t *a, void *backing, size_t cap);
void *arena_alloc(arena_t *a, size_t bytes, size_t align);
size_t arena_remaining(const arena_t *a);

#define ARENA_NEW(arena, T)        ((T *)arena_alloc((arena), sizeof(T), _Alignof(T)))
#define ARENA_NEW_N(arena, T, n)   ((T *)arena_alloc((arena), sizeof(T) * (n), _Alignof(T)))

#endif
