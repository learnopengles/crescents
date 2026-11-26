#include "world/cells.h"
#include "core/assert.h"

#include <math.h>
#include <string.h>

#define CELLS_MAX_GRID (1u << 20) /* cells in the box round the instances */

static const f32 *item_f32(u8 *items, u32 stride, u32 i) {
    return (const f32 *)(items + (size_t)i * stride);
}

u32 cells_sort(void *items, u32 count, u32 stride, f32 cell_m, cell_t *cells, u32 max_cells, arena_t *scratch) {
    ASSERT(items != NULL && stride >= 4 * sizeof(f32) && stride % sizeof(f32) == 0 && cell_m > 0.0f);
    if (count == 0)
        return 0;
    u8 *base = (u8 *)items;
    i32 lo[3], hi[3];
    for (u32 i = 0; i < count; i++) {
        const f32 *p = item_f32(base, stride, i);
        for (int c = 0; c < 3; c++) {
            i32 k = (i32)floorf(p[c] / cell_m);
            lo[c] = i == 0 || k < lo[c] ? k : lo[c];
            hi[c] = i == 0 || k > hi[c] ? k : hi[c];
        }
    }
    u32 n[3] = { (u32)(hi[0] - lo[0] + 1), (u32)(hi[1] - lo[1] + 1), (u32)(hi[2] - lo[2] + 1) };
    ASSERT((u64)n[0] * n[1] * n[2] <= CELLS_MAX_GRID);
    u32 grid = n[0] * n[1] * n[2];

    size_t mark  = scratch->used;
    u32   *start = ARENA_NEW_N(scratch, u32, grid + 1);
    u32   *dest  = ARENA_NEW_N(scratch, u32, count);
    u8    *held  = ARENA_NEW_N(scratch, u8, stride);
    for (u32 i = 0; i < count; i++) {
        const f32 *p = item_f32(base, stride, i);
        u32 k[3];
        for (int c = 0; c < 3; c++)
            k[c] = (u32)((i32)floorf(p[c] / cell_m) - lo[c]);
        dest[i] = (k[2] * n[1] + k[1]) * n[0] + k[0];
        start[dest[i] + 1]++;
    }
    u32 used = 0;
    for (u32 g = 0; g < grid; g++) {
        if (start[g + 1] > 0) {
            ASSERT(used < max_cells);
            cells[used++] = (cell_t){ .first = start[g], .count = start[g + 1] };
        }
        start[g + 1] += start[g];
    }
    for (u32 i = 0; i < count; i++) /* stable: a cell's instances in their order */
        dest[i] = start[dest[i]]++;

    /* Each cycle of the permutation in turn, through one held instance. */
    for (u32 i = 0; i < count; i++) {
        while (dest[i] != i) {
            u32 to = dest[i];
            memcpy(held, base + (size_t)to * stride, stride);
            memcpy(base + (size_t)to * stride, base + (size_t)i * stride, stride);
            memcpy(base + (size_t)i * stride, held, stride);
            dest[i]  = dest[to];
            dest[to] = to;
        }
    }
    scratch->used = mark;

    for (u32 c = 0; c < used; c++) {
        cell_t *cell = &cells[c];
        for (u32 i = cell->first; i < cell->first + cell->count; i++) {
            const f32 *p = item_f32(base, stride, i);
            for (int a = 0; a < 3; a++) {
                cell->lo[a] = i == cell->first || p[a] < cell->lo[a] ? p[a] : cell->lo[a];
                cell->hi[a] = i == cell->first || p[a] > cell->hi[a] ? p[a] : cell->hi[a];
            }
            cell->size = p[3] > cell->size ? p[3] : cell->size;
        }
    }
    return used;
}
