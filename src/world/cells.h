#ifndef ECLIPSE_WORLD_CELLS_H
#define ECLIPSE_WORLD_CELLS_H

#include "core/arena.h"
#include "core/types.h"

/* Instances grouped by where they are, so that a renderer can leave out
   what it cannot see and choose a level of detail per group. A grid of
   cubes cell_m on a side, anchored at the origin: cell (i, j, k) holds the
   positions in [i, i + 1) cell_m along x, j along y, k along z. Pure and
   deterministic. */

/* One occupied cell: instances [first, first + count), a box holding all
   their positions, and the largest size among them. */
typedef struct {
    u32 first, count;
    f32 lo[3], hi[3];
    f32 size;
} cell_t;

/* Sorts `count` instances of `stride` bytes in place by their cell, cells
   in order of k, then j, then i; within a cell the instances keep their
   order. Each instance starts with its position (3 f32) and its size
   (f32), as tree_instance_t and garden_instance_t do. Writes the occupied
   cells, in that order, to `cells` (room for `max_cells`) and returns how
   many. Scratch from `scratch`, given back. */
u32 cells_sort(void *items, u32 count, u32 stride, f32 cell_m, cell_t *cells, u32 max_cells, arena_t *scratch);

#endif
