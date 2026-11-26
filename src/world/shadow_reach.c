#include "world/shadow_reach.h"

#include <math.h>

bool shadow_ray_moved(fvec3 before, fvec3 after, f64 limit, bool flat_receiver) {
    f64 dx = (f64)after.x - before.x, dy = (f64)after.y - before.y, dz = (f64)after.z - before.z;
    if (flat_receiver && limit > 0) {
        if (before.y <= 0 || after.y <= 0)
            return true;
        /* The projected edge moves by its height times the change of slope.
           Keep the division in double, including at the horizon. */
        dx = (f64)after.x / after.y - (f64)before.x / before.y;
        dz = (f64)after.z / after.y - (f64)before.z / before.y;
        dy = 0;
    }
    /* In a map perpendicular to before, the true ray spans at most the
       chord times its length (sin(angle) <= 2 sin(angle/2)). */
    return dx * dx + dy * dy + dz * dz > limit * limit;
}

static bool direction_reaches(fvec3 d, const f32 lower[3], const f32 upper[3], f32 length) {
    f32 near = 0, far = length;
    for (int c = 0; c < 3; c += 2) {
        f32 v = c == 0 ? d.x : d.z;
        if (fabsf(v) < 1e-8f) {
            if (lower[c] > 0 || upper[c] < 0)
                far = -1;
        } else {
            f32 t0 = lower[c] / v, t1 = upper[c] / v;
            near = fmaxf(near, fminf(t0, t1));
            far = fminf(far, fmaxf(t0, t1));
        }
    }
    /* Clip x/z first; test the bounded height interval by multiplying.
       In particular, never divide by a near-zero sun height. */
    return near <= far && d.y * far >= lower[1] && d.y * near <= upper[1];
}

static bool row_reaches(const eclipse_sun_sweep_t *sweep, int z, int x0, int x1,
                        const f32 lower[3], const f32 upper[3], f32 length, u32 *recent) {
    int first = z * ECLIPSE_SWEEP_GRID_SIZE + x0, last = z * ECLIPSE_SWEEP_GRID_SIZE + x1 + 1;
    for (u32 i = sweep->cell_offsets[first]; i < sweep->cell_offsets[last]; i++)
        if (direction_reaches(sweep->directions[i], lower, upper, length)) {
            if (recent)
                *recent = i;
            return true;
        }
    return false;
}

bool shadow_sweep_reaches(const eclipse_sun_sweep_t *sweep, const f32 lo[3], const f32 hi[3],
                          const f32 receiver_lo[3], const f32 receiver_hi[3], u32 *recent) {
    if (hi[1] <= receiver_lo[1])
        return false;
    f32 lower[3], upper[3], length2 = 0;
    for (int c = 0; c < 3; c++) {
        lower[c] = lo[c] - receiver_hi[c];
        upper[c] = hi[c] - receiver_lo[c];
        f32 extent = fmaxf(fabsf(lower[c]), fabsf(upper[c]));
        length2 += extent * extent;
    }
    /* The longest segment joining these boxes bounds every useful ray:
       after the shadow leaves the slab there are no more receivers. This
       avoids unbounded d.x/d.y and d.z/d.y near sunrise/sunset. Expand the
       displacement box by the cover's angular error at that finite length. */
    f32 length = sqrtf(length2), margin = length * sweep->angular_margin + 1e-5f;
    for (int c = 0; c < 3; c++) {
        lower[c] -= margin;
        upper[c] += margin;
    }
    /* Adjacent casters often share a ray. A hit uses the same slab test
       as the grid search. */
    if (recent && *recent < sweep->count && direction_reaches(sweep->directions[*recent], lower, upper, length))
        return true;
    /* Enclose the already padded displacement box in a sphere. Double
       intermediates keep the cone conservative for thin or distant boxes. */
    double centre[3], c2 = 0, r2 = 0;
    for (int c = 0; c < 3; c++) {
        centre[c] = ((double)lower[c] + upper[c]) * 0.5;
        double half = ((double)upper[c] - lower[c]) * 0.5;
        c2 += centre[c] * centre[c];
        r2 += half * half;
    }
    if (!sweep->cell_offsets || !(c2 > r2) || !isfinite(c2 + r2)) {
        for (u32 i = 0; i < sweep->count; i++)
            if (direction_reaches(sweep->directions[i], lower, upper, length)) {
                if (recent)
                    *recent = i;
                return true;
            }
        return false;
    }
    double inverse = 1 / sqrt(c2);
    f32 ax = (f32)(centre[0] * inverse), az = (f32)(centre[2] * inverse);
    /* rho = 2 sin(asin(R/|c|)/2), rationalized to avoid cancellation.
       The chord bounds each coordinate difference. Padding covers float
       direction normalization, slab arithmetic and cell-bound rounding. */
    double sin2 = r2 / c2;
    f32 rho = (f32)sqrt(2 * sin2 / (1 + sqrt(1 - sin2))) + 1e-5f;
    int x0 = eclipse_sweep_cell(ax - rho), x1 = eclipse_sweep_cell(ax + rho);
    int z0 = eclipse_sweep_cell(az - rho), z1 = eclipse_sweep_cell(az + rho);
    int x = eclipse_sweep_cell(ax), z = eclipse_sweep_cell(az);
    int rings = x - x0;
    if (x1 - x > rings) rings = x1 - x;
    if (z - z0 > rings) rings = z - z0;
    if (z1 - z > rings) rings = z1 - z;
    /* Axis cell first, then square rings clipped to the query rectangle.
       Each candidate cell is visited once; a hit usually stops near the axis. */
    for (int ring = 0; ring <= rings; ring++) {
        int left = x - ring, right = x + ring, bottom = z - ring, top = z + ring;
        int begin = left < x0 ? x0 : left, end = right > x1 ? x1 : right;
        if (bottom >= z0 && row_reaches(sweep, bottom, begin, end, lower, upper, length, recent))
            return true;
        if (ring && top <= z1 && row_reaches(sweep, top, begin, end, lower, upper, length, recent))
            return true;
        int first = bottom + 1 < z0 ? z0 : bottom + 1;
        int last = top - 1 > z1 ? z1 : top - 1;
        for (int row = first; row <= last; row++) {
            if (left >= x0 && row_reaches(sweep, row, left, left, lower, upper, length, recent))
                return true;
            if (right <= x1 && row_reaches(sweep, row, right, right, lower, upper, length, recent))
                return true;
        }
    }
    return false;
}

shadow_cone_t shadow_cone(fvec3 sun, f32 angle) {
    shadow_cone_t cone = { .axis = { sun.x, sun.y, sun.z } };
    f64 *axis = cone.axis;
    f64 inv = 1 / sqrt(axis[0]*axis[0] + axis[1]*axis[1] + axis[2]*axis[2]);
    for (int c = 0; c < 3; c++)
        axis[c] *= inv;
    f64 cosine = cos(angle);
    cone.cos2 = cosine * cosine - 1e-14;
    cone.margin_per_m = sqrt(1.0 - cone.cos2) + 1e-12;
    return cone;
}

/* A shadow touches iff some displacement q = caster - receiver lies in
   the sun cone. These displacements fill an AABB, clipped to q.y >= 0.
   Maximize sun.q / |q| on it. On a face with fixed coordinates A and free
   coordinates F, stationarity gives q_F = sun_F |q_A|^2 / (sun_A.q_A).
   A positive maximum is either that point, a boundary of the face, or a
   ray parallel to sun (also met on a face). Enumerating the 26 faces,
   edges and corners is therefore exact apart from outward rounding. No
   sun-height division or near-horizon unbounded projection is needed. */
bool shadow_cone_reaches(const shadow_cone_t *cone, const f32 lo[3], const f32 hi[3],
                         const f32 receiver_lo[3], const f32 receiver_hi[3]) {
    if (hi[1] < receiver_lo[1])
        return false;
    const f64 *axis = cone->axis;
    double lower[3], upper[3];
    double length_bound = 0;
    bool origin = true;
    for (int c = 0; c < 3; c++) {
        lower[c] = (double)lo[c] - receiver_hi[c];
        upper[c] = (double)hi[c] - receiver_lo[c];
        /* Outward error allowance for float world bounds and projection. */
        double pad = 1e-6 * (1 + fmax(fabs(lower[c]), fabs(upper[c])));
        lower[c] -= pad;
        upper[c] += pad;
        if (c == 1)
            lower[c] = fmax(0, lower[c]);
        length_bound += fmax(fabs(lower[c]), fabs(upper[c]));
        origin &= lower[c] <= 0 && upper[c] >= 0;
    }
    if (origin)
        return true;
    /* A point in the cone lies within |q| sin(cone) of the forward axis.
       Reject boxes the axis misses even after this padding, including
       the exact test's angular allowance. A hit still needs the face test. */
    double margin = length_bound * cone->margin_per_m;
    double near = 0, far = INFINITY;
    for (int c = 0; c < 3; c++) {
        double a = lower[c] - margin, b = upper[c] + margin;
        if (axis[c] == 0) {
            if (a > 0 || b < 0)
                return false;
        } else {
            double t0 = a / axis[c], t1 = b / axis[c];
            near = fmax(near, fmin(t0, t1));
            far = fmin(far, fmax(t0, t1));
        }
    }
    if (near > far)
        return false;
    for (int face = 1; face < 27; face++) {
        int state[3], code = face;
        double q[3], fixed2 = 0, fixed_dot = 0;
        bool free = false;
        for (int c = 0; c < 3; c++, code /= 3) {
            state[c] = code % 3; /* free, lower, upper */
            q[c] = state[c] == 1 ? lower[c] : upper[c];
            if (state[c]) {
                fixed2 += q[c] * q[c];
                fixed_dot += axis[c] * q[c];
            } else {
                free = true;
            }
        }
        if (free && fixed_dot <= 0)
            continue;
        bool inside = true;
        double dot = 0, length2 = 0;
        for (int c = 0; c < 3; c++) {
            if (!state[c])
                q[c] = axis[c] * fixed2 / fixed_dot;
            inside &= q[c] >= lower[c] && q[c] <= upper[c];
            dot += axis[c] * q[c];
            length2 += q[c] * q[c];
        }
        if (inside && dot >= 0 && dot * dot >= cone->cos2 * length2)
            return true;
    }
    return false;
}
