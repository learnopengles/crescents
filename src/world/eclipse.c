#include "world/eclipse.h"
#include "core/assert.h"

#include <math.h>

f32 eclipse_obscuration(f32 separation, f32 moon_ratio) {
    /* Double intermediates avoid cancellation near either contact. */
    double d = separation, k = moon_ratio;
    if (d >= 1.0 + k)
        return 0.0f;
    if (d <= fabs(k - 1.0))
        return k >= 1.0 ? 1.0f : (f32)(k * k);
    double a = (d * d + 1.0 - k * k) / (2.0 * d);
    double b = (d * d + k * k - 1.0) / (2.0 * d * k);
    a = fmax(-1.0, fmin(1.0, a));
    b = fmax(-1.0, fmin(1.0, b));
    double area = acos(a) + k * k * acos(b) -
                  0.5 * sqrt((-d + 1 + k) * (d + 1 - k) * (d - 1 + k) * (d + 1 + k));
    return (f32)(area / acos(-1.0));
}

/* The geometry of each ring is shared by all the colour channels. Keep
   the per-channel arithmetic and accumulation order of the scalar integral. */
static void visible_flux(double separation, double k, const f32 *limb_u, const f32 *limb_v,
                         f32 *out, int channels) {
    const double d         = separation;
    bool         uncovered = separation >= (f32)(1.0 + k);
    if (uncovered || separation <= k - 1.0f) {
        for (int c = 0; c < channels; c++)
            out[c] = uncovered ? 1.0f : 0.0f;
        return;
    }
    const double pi = acos(-1.0);
    const double lo = fabs(k - d), span = 1.0 - lo;
    double light[3] = { 0.0 };
    if (d > k) {
        /* The inner circle is entirely visible. Integrate I(r) 2r dr exactly. */
        double mu = sqrt(1.0 - lo * lo);
        for (int c = 0; c < channels; c++) {
            double u = limb_u[c], v = limb_v[c];
            light[c] = (1.0 - u - v) * lo * lo +
                       (2.0 * u / 3.0) * (1.0 - mu * mu * mu) +
                       v * (lo * lo - 0.5 * lo * lo * lo * lo);
        }
    }
    /* r = lo + span sin^2(theta) removes the square-root contact endpoints,
       including the limb's sqrt(1-r^2). Only integrate partially visible rings.
       Factor the squared half chord to retain precision at internal contact. */
    const int steps = 128;
    for (int i = 0; i < steps; i++) {
        double theta = (i + 0.5) * (pi / (2.0 * steps));
        double sn = sin(theta), cs = cos(theta);
        double r = lo + span * sn * sn;
        double half_chord = (r + d - k) * (r + d + k) / (4.0 * r * d);
        double share      = 2 * asin(sqrt(fmax(0, fmin(1, half_chord)))) / pi;
        double mu = sqrt(fmax(0.0, 1.0 - r * r));
        for (int c = 0; c < channels; c++) {
            double intensity = 1.0 - limb_u[c] * (1.0 - mu) - (double)limb_v[c] * r * r;
            light[c] += intensity * share * 2.0 * r * (2.0 * span * sn * cs) *
                        (pi / (2.0 * steps));
        }
    }
    /* pi cancels between angular ring measure and whole-disc light. */
    for (int c = 0; c < channels; c++)
        out[c] = (f32)(light[c] / (1.0 - limb_u[c] / 3.0 - limb_v[c] / 2.0));
}

f32 eclipse_visible_flux(double separation, f32 k, f32 limb_u, f32 limb_v) {
    f32 flux;
    visible_flux(separation, k, &limb_u, &limb_v, &flux, 1);
    return flux;
}

void eclipse_flux_table(f32 k, f32 out[ECLIPSE_FLUX_TABLE_SIZE][4]) {
    const f32 limb_u[3] = ECLIPSE_LIMB_U_RGB, limb_v[3] = ECLIPSE_LIMB_V_RGB;
    /* At inner contact the parabolic sliver has area
       (4/3) sqrt(2k/(k-1)) delta^(3/2), delta = 2u^2. Dividing by pi
       and weighting the limb by the mean disc intensity gives F/u^3. */
    double area = 16 / (3 * acos(-1.0)) * sqrt(k / (k - 1.0));
    for (int c = 0; c < 3; c++)
        out[0][c] = (f32)(area * (1.0 - limb_u[c] - limb_v[c]) /
                          (1.0 - limb_u[c] / 3.0 - limb_v[c] / 2.0));
    out[0][3] = 0;
    for (int i = 1; i < ECLIPSE_FLUX_TABLE_SIZE; i++) {
        double u = (double)i / (ECLIPSE_FLUX_TABLE_SIZE - 1);
        visible_flux((k - 1.0) + 2 * u * u, k, limb_u, limb_v, out[i], 3);
        for (int c = 0; c < 3; c++)
            out[i][c] = (f32)(out[i][c] / (u * u * u));
        out[i][3] = 0.0f;
    }
}

static f32 separation_for(f32 obscuration, f32 k) {
    if (obscuration == 0.0f)
        return k + 1.0f;
    f32 lo = k - 1.0f, hi = k + 1.0f;
    for (int i = 0; i < 40; i++) {
        f32 mid = (lo + hi) * 0.5f;
        if (eclipse_obscuration(mid, k) > obscuration)
            lo = mid;
        else
            hi = mid;
    }
    return (lo + hi) * 0.5f;
}

bool eclipse_point_visible(const eclipse_state_t *state, double x, double y) {
    double dx = x - state->moon_x, dy = y - state->moon_y;
    return x * x + y * y <= 1.0 && state->separation > state->moon_ratio - 1 &&
           dx * dx + dy * dy > (double)state->moon_ratio * state->moon_ratio;
}

/* Bessel's fundamental plane: x east, y celestial north, z toward the sun.
   Observer projection and cone radii follow Meeus, Elements of Solar
   Eclipses 1951-2200 (1989). */
typedef struct {
    double x, y, d, mu, l1, l2;
} elements_t;

static double radians(double deg) {
    return deg * (acos(-1.0) / 180.0);
}
static double polynomial(const double a[4], double t) {
    return a[0] + t * (a[1] + t * (a[2] + t * a[3]));
}
static elements_t elements(double ut_s) {
    const double x[4] = ECLIPSE_BESSEL_X, y[4] = ECLIPSE_BESSEL_Y;
    const double d[4] = ECLIPSE_BESSEL_D, mu[4] = ECLIPSE_BESSEL_MU;
    const double l1[4] = ECLIPSE_BESSEL_L1, l2[4] = ECLIPSE_BESSEL_L2;
    double       t = (ut_s + ECLIPSE_DELTA_T_S - ECLIPSE_T0_S) / 3600.0;
    return (
        elements_t){ polynomial(x, t),
                     polynomial(y, t),
                     radians(polynomial(d, t)),
                     radians(polynomial(mu, t) - ECLIPSE_DELTA_T_S * ECLIPSE_SIDEREAL_DEG_PER_S),
                     polynomial(l1, t),
                     polynomial(l2, t) };
}

/* Meeus AA ch. 12,22: apparent sidereal time (IAU 1982 GMST + the four
   leading nutation terms). The truncated nutation is accurate to < 1 arcsec. */
static double gast(double ut_s) {
    double days  = ECLIPSE_DATE_JD - 2451545.0 + ut_s / 86400.0;
    double t     = days / 36525.0;
    double omega = radians(125.04452 - 1934.136261 * t);
    double ls = radians(280.4665 + 36000.7698 * t), lm = radians(218.3165 + 481267.8813 * t);
    double psi =
        -17.20 * sin(omega) - 1.32 * sin(2 * ls) - 0.23 * sin(2 * lm) + 0.21 * sin(2 * omega);
    double gmst =
        280.46061837 + 360.98564736629 * days + 0.000387933 * t * t - t * t * t / 38710000.0;
    return radians(fmod(gmst + psi * cos(radians(23.439291 - 0.0130042 * t)) / 3600.0, 360.0));
}

static fvec3 hour_direction(double phi, double h, double d) {
    return (fvec3){ (f32)(cos(d) * sin(h)), (f32)(sin(phi) * sin(d) + cos(phi) * cos(d) * cos(h)),
                    (f32)(cos(phi) * sin(d) - sin(phi) * cos(d) * cos(h)) };
}
fvec3 eclipse_equatorial_direction(const eclipse_state_t *state, double ra_deg, double dec_deg) {
    return hour_direction(state->latitude, state->local_sidereal - radians(ra_deg),
                          radians(dec_deg));
}

static void observer(const eclipse_place_t *p, elements_t e, double *xi, double *eta,
                     double *zeta) {
    double b   = 1.0 - ECLIPSE_WGS84_FLATTENING;
    double phi = p->latitude, h = e.mu + p->longitude;
    double n  = 1.0 / sqrt(cos(phi) * cos(phi) + b * b * sin(phi) * sin(phi));
    double rc = n * cos(phi), rs = b * b * n * sin(phi);
    *xi   = rc * sin(h);
    *eta  = rs * cos(e.d) - rc * cos(h) * sin(e.d);
    *zeta = rs * sin(e.d) + rc * cos(h) * cos(e.d);
}
typedef enum { AXIS_DISTANCE, OUTER_CONE, INNER_CONE } cone_t;

static double distance_at(const eclipse_place_t *p, double ut_s, cone_t cone) {
    elements_t e = elements(ut_s);
    double     xi, eta, zeta;
    observer(p, e, &xi, &eta, &zeta);
    double distance = hypot(e.x - xi, e.y - eta);
    if (cone == INNER_CONE)
        return distance + e.l2 - zeta * ECLIPSE_TAN_F2;
    return cone == OUTER_CONE ? distance - (e.l1 - zeta * ECLIPSE_TAN_F1) : distance;
}
static double contact_ut(const eclipse_place_t *p, bool after, cone_t cone) {
    double a = p->max_ut, b = a + (after ? 7200.0 : -7200.0);
    if (!(distance_at(p, a, cone) <= 0 && distance_at(p, b, cone) >= 0))
        return NAN;
    for (int i = 0; i < 45; i++) {
        double mid = 0.5 * (a + b);
        if (distance_at(p, mid, cone) > 0)
            b = mid;
        else
            a = mid;
    }
    return 0.5 * (a + b);
}
static void finish_place(eclipse_place_t *p) {
    p->c1_ut        = contact_ut(p, false, OUTER_CONE);
    p->c4_ut        = contact_ut(p, true, OUTER_CONE);
    elements_t e    = elements(p->max_ut);
    fvec3      sun  = hour_direction(p->latitude, e.mu + p->longitude, e.d);
    p->max_altitude = asin(sun.y);
    double     xi0, eta0, z0, xi1, eta1, z1;
    observer(p, e, &xi0, &eta0, &z0);
    /* Local cone radii are solar + lunar and solar - lunar in the
       fundamental plane. Their half-sum is one solar radius in Earth units. */
    double outer = e.l1 - z0 * ECLIPSE_TAN_F1, inner = e.l2 - z0 * ECLIPSE_TAN_F2;
    p->moon_ratio         = (f32)((outer - inner) / (outer + inner));
    p->km_per_disc_unit   = (f32)(0.5 * (outer + inner) * ECLIPSE_EARTH_EQUATORIAL_KM);
    p->partial_separation = separation_for(ECLIPSE_SLIDER_PARTIAL_END, p->moon_ratio);
    p->c2_ut              = contact_ut(p, false, INNER_CONE);
    p->c3_ut              = contact_ut(p, true, INNER_CONE);
    elements_t before = elements(p->max_ut - 0.5), after = elements(p->max_ut + 0.5);
    observer(p, before, &xi0, &eta0, &z0);
    observer(p, after, &xi1, &eta1, &z1);
    /* Incoming moon-centre offset, celestial north through east. */
    p->position_angle =
        atan2(-((after.x - xi1) - (before.x - xi0)), -((after.y - eta1) - (before.y - eta0)));
}
eclipse_place_t eclipse_local_circumstances(double lat_deg, double lon_deg) {
    eclipse_place_t p = { .latitude = radians(lat_deg), .longitude = radians(lon_deg) };
    double          a = 16 * 3600.0, b = 21 * 3600.0;
    /* Unimodal distance through this eclipse; ternary search avoids derivative
       singularities for an observer exactly on the central axis. */
    for (int i = 0; i < 65; i++) {
        double c = a + (b - a) / 3, d = b - (b - a) / 3;
        if (distance_at(&p, c, AXIS_DISTANCE) < distance_at(&p, d, AXIS_DISTANCE))
            b = d;
        else
            a = c;
    }
    p.max_ut = 0.5 * (a + b);
    finish_place(&p);
    return p;
}

/* Ray (x,y,z) in the fundamental plane intersected with the ellipsoid:
   x^2 + (-y sin d + z cos d)^2 + (y cos d + z sin d)^2/b^2 = 1. */
static double axis_intersection(double ut_s, double *z) {
    elements_t e = elements(ut_s);
    double     b = 1.0 - ECLIPSE_WGS84_FLATTENING, k = 1 / (b * b) - 1;
    double     a = 1 + k * sin(e.d) * sin(e.d), half_b = k * e.y * cos(e.d) * sin(e.d);
    double     c    = e.x * e.x + e.y * e.y * (1 + k * cos(e.d) * cos(e.d)) - 1;
    double     disc = half_b * half_b - a * c;
    *z              = (-half_b + sqrt(fmax(0, disc))) / a;
    return disc;
}
static double path_limit(bool end) {
    double inside  = ECLIPSE_T0_S - ECLIPSE_DELTA_T_S;
    double outside = inside + (end ? 7200 : -7200), z;
    for (int i = 0; i < 48; i++) {
        double mid = 0.5 * (inside + outside);
        if (axis_intersection(mid, &z) >= 0)
            inside = mid;
        else
            outside = mid;
    }
    return inside;
}
f32 eclipse_path_from_ut(double ut_s) {
    double start = path_limit(false), end = path_limit(true);
    return f32_clamp((f32)((ut_s - start) / (end - start)), 0, 1);
}
f32 eclipse_reference_path(void) {
    return eclipse_path_from_ut(ECLIPSE_REFERENCE_MAX_UT_S);
}
f32 eclipse_start_path(void) {
    return eclipse_path_from_ut(ECLIPSE_START_MAX_UT_S);
}
/* The central-line place at this UT, without its contacts. */
static eclipse_place_t central_point(double ut_s) {
    double z;
    double disc = axis_intersection(ut_s, &z);
    ASSERT(disc >= 0);
    elements_t e     = elements(ut_s);
    double     b     = 1.0 - ECLIPSE_WGS84_FLATTENING;
    double     polar = e.y * cos(e.d) + z * sin(e.d), equatorial = -e.y * sin(e.d) + z * cos(e.d);
    eclipse_place_t p     = { .latitude  = atan2(polar, b * b * hypot(e.x, equatorial)),
                              .longitude = atan2(e.x, equatorial) - e.mu,
                              .max_ut    = ut_s,
                              .central_line = true };
    double          turn  = 2 * acos(-1.0);
    p.longitude          -= turn * floor((p.longitude + acos(-1.0)) / turn);
    return p;
}
eclipse_place_t eclipse_central_at_ut(double ut_s) {
    eclipse_place_t p = central_point(ut_s);
    finish_place(&p);
    return p;
}
eclipse_place_t eclipse_place_from_path(f32 path) {
    double start = path_limit(false), end = path_limit(true);
    return eclipse_central_at_ut(start + f32_clamp(path, 0, 1) * (end - start));
}
/* The squared chord between two places on the unit sphere. */
static double chord2(const eclipse_place_t *p, double lat, double lon) {
    double dx = cos(p->latitude) * cos(p->longitude) - cos(lat) * cos(lon);
    double dy = cos(p->latitude) * sin(p->longitude) - cos(lat) * sin(lon);
    double dz = sin(p->latitude) - sin(lat);
    return dx * dx + dy * dy + dz * dz;
}
f32 eclipse_path_nearest(double lat_deg, double lon_deg, double *distance_km) {
    enum { SAMPLES = 256 };
    double start = path_limit(false), end = path_limit(true), step = (end - start) / SAMPLES;
    double lat = radians(lat_deg), lon = radians(lon_deg), least = INFINITY;
    int    nearest = 0;
    for (int i = 0; i <= SAMPLES; i++) {
        eclipse_place_t c = central_point(start + i * step);
        double          d = chord2(&c, lat, lon);
        if (d < least) {
            least   = d;
            nearest = i;
        }
    }
    /* The line bends little between samples, so the distance has one
       minimum between the neighbours of the nearest sample. */
    double a = start + (nearest > 0 ? nearest - 1 : 0) * step;
    double b = start + (nearest < SAMPLES ? nearest + 1 : SAMPLES) * step;
    for (int i = 0; i < 60; i++) {
        double          u = a + (b - a) / 3, v = b - (b - a) / 3;
        eclipse_place_t cu = central_point(u), cv = central_point(v);
        if (chord2(&cu, lat, lon) < chord2(&cv, lat, lon))
            b = v;
        else
            a = u;
    }
    /* At the ends of the line the ground speed is unbounded: keep the
       end itself when the search stops short of it. */
    eclipse_place_t c = central_point(0.5 * (a + b));
    if (chord2(&c, lat, lon) > least)
        c = central_point(start + nearest * step);
    if (distance_km)
        *distance_km = 2 * asin(fmin(1, 0.5 * sqrt(chord2(&c, lat, lon)))) * ECLIPSE_EARTH_EQUATORIAL_KM;
    return f32_clamp((f32)((c.max_ut - start) / (end - start)), 0, 1);
}

eclipse_sun_sweep_t eclipse_sun_sweep(arena_t *scratch) {
    double start = path_limit(false), end = path_limit(true);
    eclipse_place_t first = eclipse_central_at_ut(start), last = eclipse_central_at_ut(end);
    /* For the pinned 2024 Besselian curve longitude increases, while latitude
       has one northern maximum (and its minimum at an endpoint). Solve that
       maximum, rather than sampling Path uniformly: its derivative is
       singular at the two tangent endpoints. */
    double a = start, b = end;
    for (int i = 0; i < 50; i++) {
        double c = a + (b - a) / 3, d = b - (b - a) / 3;
        if (eclipse_central_at_ut(c).latitude < eclipse_central_at_ut(d).latitude)
            a = c;
        else
            b = d;
    }
    double phi0 = fmin(first.latitude, last.latitude) - 1e-6;
    double phi1 = eclipse_central_at_ut((a + b) / 2).latitude + 1e-6;
    /* contact_ut brackets every contact within max_ut +/- 7200 s. mu and
       declination are increasing on this bracket (their polynomial
       derivatives are positive). Their endpoint bounds therefore cover
       all travel values, including contacts below the horizon. The Cartesian
       latitude/hour-angle envelope deliberately includes extra suns. */
    elements_t before = elements(start - 7200), after = elements(end + 7200);
    double h0 = before.mu + first.longitude, h1 = after.mu + last.longitude;
    double declination = (before.d + after.d) / 2;
    const double step = radians(1);
    u32 np = (u32)ceil((phi1 - phi0) / step), nh = (u32)ceil((h1 - h0) / step);
    eclipse_sun_sweep_t sweep = {
        .directions = ARENA_NEW_N(scratch, fvec3, (np + 1) * (nh + 1)),
        /* Nearest grid point: <= half a step in each rotation, plus the
           declination half-range and the solar disc radius. Rotations are
           1-Lipschitz in their angles, and chord <= angle. Thus padding a
           FINITE ray of length L by L * this bound cannot miss a caster,
           even as the true sun approaches the horizon. */
        .angular_margin = (f32)(step + (after.d - before.d) / 2 +
                                atan(ECLIPSE_SUN_TAN_RADIUS) + 2e-6),
    };
    for (u32 p = 0; p <= np; p++)
        for (u32 h = 0; h <= nh; h++) {
            fvec3 d = hour_direction(phi0 + (phi1 - phi0) * p / np,
                                     h0 + (h1 - h0) * h / nh, declination);
            if (d.y < -sweep.angular_margin)
                continue;
            /* For the nearby above-horizon directions covered by this grid
               point, clamping to the horizon only reduces angular error. */
            if (d.y < 0) {
                d.y = 0;
                d = fvec3_normalize(d);
            }
            sweep.directions[sweep.count++] = d;
        }
    enum { CELLS = ECLIPSE_SWEEP_GRID_SIZE * ECLIPSE_SWEEP_GRID_SIZE };
    sweep.cell_offsets = ARENA_NEW_N(scratch, u32, CELLS + 1);
    for (u32 i = 0; i < sweep.count; i++) {
        fvec3 d = sweep.directions[i];
        int cell = eclipse_sweep_cell(d.z) * ECLIPSE_SWEEP_GRID_SIZE + eclipse_sweep_cell(d.x);
        sweep.cell_offsets[cell + 1]++;
    }
    for (int c = 0; c < CELLS; c++)
        sweep.cell_offsets[c + 1] += sweep.cell_offsets[c];
    size_t mark = scratch->used;
    u32 *next = ARENA_NEW_N(scratch, u32, CELLS);
    for (int c = 0; c < CELLS; c++)
        next[c] = sweep.cell_offsets[c];
    /* In-place bucket sort: swap each misplaced direction into its cell's
       next free slot. Only order changes, never the direction's bits. */
    for (int c = 0; c < CELLS; c++)
        while (next[c] < sweep.cell_offsets[c + 1]) {
            fvec3 d = sweep.directions[next[c]];
            int cell = eclipse_sweep_cell(d.z) * ECLIPSE_SWEEP_GRID_SIZE + eclipse_sweep_cell(d.x);
            if (cell == c) {
                next[c]++;
            } else {
                u32 to = next[cell]++;
                sweep.directions[next[c]] = sweep.directions[to];
                sweep.directions[to] = d;
            }
        }
    scratch->used = mark;
    return sweep;
}

static void set_sun_and_moon(eclipse_state_t *state, bool after, const eclipse_place_t *place) {
    double d = state->separation, edge = place->moon_ratio - 1.0;
    double inner = after ? place->c3_ut : place->c2_ut, outer = after ? place->c4_ut : place->c1_ut;
    state->ut_s  = d >= edge ? inner + (d - edge) * 0.5 * (outer - inner)
                             : place->max_ut + d / edge * (inner - place->max_ut);
    elements_t e = elements(state->ut_s);
    double     h = e.mu + place->longitude, phi = place->latitude;
    state->latitude       = phi;
    state->local_sidereal = gast(state->ut_s) + place->longitude;
    state->sun_dir        = hour_direction(phi, h, e.d);
    state->sun_right      = fvec3_normalize(fvec3_cross(state->sun_dir, (fvec3){ 0, 1, 0 }));
    state->sun_up         = fvec3_cross(state->sun_right, state->sun_dir);
    fvec3  east           = hour_direction(phi, h - acos(-1.0) / 2, 0);
    fvec3  north          = { (f32)(-sin(e.d) * sin(h)),
                              (f32)(sin(phi) * cos(e.d) - cos(phi) * sin(e.d) * cos(h)),
                              (f32)(cos(phi) * cos(e.d) + sin(phi) * sin(e.d) * cos(h)) };
    fvec3  incoming       = fvec3_add(fvec3_scale(east, (f32)sin(place->position_angle)),
                                      fvec3_scale(north, (f32)cos(place->position_angle)));
    double theta = atan2(fvec3_dot(incoming, state->sun_up), fvec3_dot(incoming, state->sun_right));
    double sign  = after ? -1 : 1;
    state->moon_x = sign * d * cos(theta);
    state->moon_y = sign * d * sin(theta);
}

/* Use the actual float breakpoints on each side. Reflecting travel first
   would move the egress endpoint by half an ulp. */
static double travel_break(bool after, f32 half) {
    f32 ingress = 0.5f * half;
    return after ? 1.0f - ingress : ingress;
}

f32 eclipse_travel_for_ut(double ut_s, const eclipse_place_t *p) {
    ASSERT(p->central_line);
    if (ut_s == p->max_ut)
        return 0.5f;
    bool   after = ut_s > p->max_ut;
    double outer = after ? p->c4_ut : p->c1_ut, inner = after ? p->c3_ut : p->c2_ut;
    double contact = travel_break(after, ECLIPSE_TRAVEL_SECOND_CONTACT);
    double partial = travel_break(after, ECLIPSE_TRAVEL_PARTIAL_END);
    double edge = p->moon_ratio - 1.0, u = (ut_s - p->max_ut) / (inner - p->max_ut);
    if (u <= 1)
        return (f32)(0.5 + u * (contact - 0.5));
    double d = edge + 2 * (ut_s - inner) / (outer - inner);
    if (d <= p->partial_separation)
        return (f32)(contact + (partial - contact) * (d - edge) / (p->partial_separation - edge));
    double f = eclipse_obscuration((f32)d, p->moon_ratio) / ECLIPSE_SLIDER_PARTIAL_END;
    return (f32)((after ? 1.0 : 0.0) + (partial - (after ? 1.0 : 0.0)) * f);
}

/* A radial ring cut by the Moon and the level horizon. Angles are
   relative to disc up. At most two pieces remain across the angle seam. */
typedef struct {
    double centre, height, d, k;
} aperture_t;
static aperture_t aperture(const eclipse_state_t *s) {
    return (aperture_t){ atan2(s->moon_x, -s->moon_y),
                         s->sun_dir.y / (ECLIPSE_SUN_TAN_RADIUS * (double)s->sun_up.y),
                         s->separation, s->moon_ratio };
}

static double ring_arc(aperture_t a, double r, double fraction, double *angle) {
    const double pi = acos(-1.0);
    if (r + a.d <= a.k)
        return 0;
    double width =
        r <= a.d - a.k
            ? pi
            : 2 * asin(sqrt(fmin(1, ((r + a.d - a.k) * (r + a.d + a.k)) / (4 * r * a.d))));
    double horizon = r <= a.height ? pi : pi / 2 + asin(a.height / r);
    double span    = 0, lower[2], sizes[2];
    int    pieces  = 0;
    for (int turn = -1; turn <= 1; turn++) {
        double centre = a.centre + turn * 2 * pi;
        double lo = fmax(-horizon, centre - width), hi = fmin(horizon, centre + width);
        if (hi > lo) {
            lower[pieces]    = lo;
            sizes[pieces++]  = hi - lo;
            span            += hi - lo;
        }
    }
    if (angle && pieces) {
        double at = fraction * span;
        *angle    = pieces == 2 && at >= sizes[0] ? lower[1] + (at - sizes[0]) : lower[0] + at;
    }
    return span;
}

/* The most distant admitted point from the Moon moves monotonically
   outwards with ring radius: along the anti-lunar ray, or along the
   horizon chord when that ray is clipped. Find the support BEFORE
   integrating, even if only a sliver at the rim clears the horizon. */
static double first_ring(aperture_t a) {
    double lo = fmax(0, a.k - a.d), hi = 1;
    if (ring_arc(a, 1, 0, NULL) == 0)
        return 1;
    if (a.height >= 1 || a.d > a.k || cos(a.centre) >= -a.height)
        return lo;
    for (int i = 0; i < 52; i++) {
        double m = (lo + hi) / 2;
        if (ring_arc(a, m, 0, NULL) > 0)
            hi = m;
        else
            lo = m;
    }
    return lo;
}

static void horizon_flux(const eclipse_state_t *s, f32 out[3]) {
    aperture_t   a  = aperture(s);
    const double pi = acos(-1.0), first = first_ring(a);
    const f32    u[3] = ECLIPSE_LIMB_U_RGB, v[3] = ECLIPSE_LIMB_V_RGB;
    double       sum[3] = { 0 };
    double       split  = fmax(first, fmin(1, a.d - a.k));
    for (int band = 0; band < 2; band++) {
        double lo = band ? split : first, hi = band ? 1 : split;
        if (hi <= lo)
            continue;
        for (int i = 0; i < 128; i++) {
            double theta = (i + 0.5) * pi / 256, sn = sin(theta), r = lo + (hi - lo) * sn * sn;
            double weight = ring_arc(a, r, 0, NULL) * r * (hi - lo) * sn * cos(theta) / 128;
            double mu     = sqrt(fmax(0, 1 - r * r));
            for (int c = 0; c < 3; c++)
                sum[c] += weight * (1 - u[c] * (1 - mu) - v[c] * r * r);
        }
    }
    for (int c = 0; c < 3; c++)
        out[c] = (f32)(sum[c] / (1 - u[c] / 3 - v[c] / 2));
}

static eclipse_state_t state_from_distance(double d, bool after, const eclipse_place_t *place) {
    ASSERT(place->central_line);
    eclipse_state_t state = { .separation       = d,
                              .moon_ratio       = place->moon_ratio,
                              .km_per_disc_unit = place->km_per_disc_unit,
                              .obscuration      = eclipse_obscuration((f32)d, place->moon_ratio) };
    set_sun_and_moon(&state, after, place);
    const f32 u[3] = ECLIPSE_LIMB_U_RGB, v[3] = ECLIPSE_LIMB_V_RGB;
    visible_flux(d, place->moon_ratio, u, v, state.visible_flux_rgb, 3);
    for (int c = 0; c < 3; c++)
        state.direct_flux_rgb[c]  = state.sun_dir.y > 0 ? state.visible_flux_rgb[c] : 0;
    if (state.sun_dir.y > 0 && state.sun_dir.y < ECLIPSE_SUN_TAN_RADIUS &&
        d > place->moon_ratio - 1)
        horizon_flux(&state,state.direct_flux_rgb);
    return state;
}
eclipse_state_t eclipse_state_from_slider_at_place(f32 slider, const eclipse_place_t *place) {
    double s = f32_clamp(slider, 0, 1), pe = ECLIPSE_SLIDER_PARTIAL_END;
    double d = s <= pe ? separation_for((f32)s, place->moon_ratio)
                       : place->partial_separation * ((1 - s) / (1 - pe));
    return state_from_distance(d, false, place);
}
eclipse_state_t eclipse_state_for_place(f32 travel, const eclipse_place_t *place) {
    double t       = f32_clamp(travel, 0, 1);
    bool   after   = t > 0.5;
    double contact = travel_break(after, ECLIPSE_TRAVEL_SECOND_CONTACT);
    double partial = travel_break(after, ECLIPSE_TRAVEL_PARTIAL_END);
    double offset = (t - contact) / (partial - contact), edge = place->moon_ratio - 1.0;
    double d;
    if (offset <= 0)
        d = edge * ((t - 0.5) / (contact - 0.5));
    else if (offset <= 1)
        d = edge + offset * (place->partial_separation - edge);
    else
        d = separation_for(
            (f32)(ECLIPSE_SLIDER_PARTIAL_END * (after ? (1 - t) / (1 - partial) : t / partial)),
            place->moon_ratio);
    return state_from_distance(d, after, place);
}
eclipse_state_t eclipse_state_from_travel(f32 travel) {
    eclipse_place_t p = eclipse_place_from_path(eclipse_reference_path());
    return eclipse_state_for_place(travel, &p);
}

/* G(mu): the integral of I(m) m dm from 0 to mu, with I the limb darkening. */
static double limb_flux_integral(double mu) {
    const double u = ECLIPSE_LIMB_U, v = ECLIPSE_LIMB_V;
    return (1.0 - u - v) * mu * mu / 2.0 + u * mu * mu * mu / 3.0 + v * mu * mu * mu * mu / 4.0;
}

static u32 sample_clipped_rings(const eclipse_state_t *state, u32 *cursor,
                                eclipse_sun_sample_t *out, u32 count) {
    /* Rejection can miss an arbitrarily thin horizon segment. Draw
       the remainder conditionally on its illuminated rings. The CDF
       includes both angular measure and photospheric limb darkening. */
    aperture_t a     = aperture(state);
    double     first = first_ring(a);
    if (first == 1)
        return 0;
    enum { BINS = 64 };
    double cdf[BINS + 1] = { 0 };
    for (int i = 0; i < BINS; i++) {
        double r = first + (1 - first) * (i + 0.5) / BINS, mu = sqrt(1 - r * r);
        cdf[i + 1] = cdf[i] + ring_arc(a, r, 0, NULL) * r *
                                  (1 - ECLIPSE_LIMB_U * (1 - mu) - ECLIPSE_LIMB_V * r * r);
    }
    u32 written = 0;
    while (written < count) {
        u32    index   = (*cursor)++;
        double radial  = ((index * 3242174889u) + 0.5) / 4294967296.0;
        double angular = ((index * 2447445414u) + 0.5) / 4294967296.0;
        double target  = radial * cdf[BINS];
        int    bin     = 0;
        while (bin < BINS - 1 && cdf[bin + 1] <= target)
            bin++;
        double fraction = (target - cdf[bin]) / (cdf[bin + 1] - cdf[bin]);
        double r        = first + (1 - first) * (bin + fraction) / BINS, theta;
        if (ring_arc(a, r, angular, &theta) == 0) {
            r = first + (1 - first) * (bin + 0.5) / BINS;
            ring_arc(a, r, angular, &theta);
        }
        out[written++] = (eclipse_sun_sample_t){ -r * sin(theta), r * cos(theta) };
    }
    return written;
}

u32 eclipse_sun_samples(const eclipse_state_t *state, u32 *cursor, eclipse_sun_sample_t *out,
                        u32 count) {
    /* Where the visible part of the disc lies. Once the moon covers the
       sun's centre it is a crescent about the direction away from the moon:
       between the two points where the limbs cross, and no nearer the
       centre than the moon's far edge. Points are drawn in that sector and
       ring only, so a crescent of a thousandth of the disc is found as
       readily as the whole sun. */
    const double pi = acos(-1.0), k = state->moon_ratio, sep = state->separation;
    if (sep <= k - 1.0 || state->sun_dir.y <= 0.0f ||
        (state->sun_dir.y < ECLIPSE_SUN_TAN_RADIUS && state->direct_flux_rgb[1] == 0))
        return 0; /* totality or sun below the local horizon */
    double mid = 0.0, half = pi, inner = 0.0;
    if (sep < k) {
        double c = (1.0 + sep * sep - k * k) / (2.0 * sep);
        half  = pi - acos(c < -1.0 ? -1.0 : c);
        mid   = atan2(-(double)state->moon_y, -(double)state->moon_x);
        inner = k - sep;
    }
    /* The share of the limb-darkened light inside radius r is
       1 - G(mu) / G(1), mu = sqrt(1 - r^2); G is increasing on [0, 1]. A
       point uniform in (share, angle) therefore carries equal light. */
    const double whole = limb_flux_integral(1.0);
    double share_lo = 1.0 - limb_flux_integral(sqrt(1.0 - inner * inner)) / whole;

    u32 written = 0;
    for (u64 tried = 0; tried < (u64)64 * count && written < count; tried++) {
        /* A fixed low-discrepancy sequence on the unit square (R2). Verified:
           round(0.7548776662466927 * 2^32) = 3242174889,
           round(0.5698402909980532 * 2^32) = 2447445414. Unsigned wrap is
           intentional. Any run of consecutive indices is evenly spread. */
        u32 index = (*cursor)++;
        double a = (double)(0x80000000u + index * 3242174889u) / 4294967296.0;
        double b = (double)(0x80000000u + index * 2447445414u) / 4294967296.0;
        double target = whole * (1.0 - (share_lo + (1.0 - share_lo) * a));
        double lo = 0.0, hi = 1.0;
        for (int i = 0; i < 30; i++) {
            double m = 0.5 * (lo + hi);
            if (limb_flux_integral(m) < target)
                lo = m;
            else
                hi = m;
        }
        double mu = 0.5 * (lo + hi), r = sqrt(1.0 - mu * mu), angle = mid + half * (2.0 * b - 1.0);
        double x = r * cos(angle), y = r * sin(angle);
        if (eclipse_point_visible(state, x, y) && state->sun_dir.y + ECLIPSE_SUN_TAN_RADIUS *
            (state->sun_right.y*x + state->sun_up.y*y) > 0.0f)
            out[written++] = (eclipse_sun_sample_t){ x, y };
    }
    if (written < count) {
        written += sample_clipped_rings(state, cursor, out + written, count - written);
    }
    return written;
}

fvec3 eclipse_disc_direction(const eclipse_state_t *state, double x, double y) {
    /* Near a grazing horizon the vertical component can be much smaller
       than either summand. Narrow only after projecting the disc point. */
    double t = ECLIPSE_SUN_TAN_RADIUS;
    fvec3 ray = {
        (f32)(state->sun_dir.x + t * (x * state->sun_right.x + y * state->sun_up.x)),
        (f32)(state->sun_dir.y + t * (x * state->sun_right.y + y * state->sun_up.y)),
        (f32)(state->sun_dir.z + t * (x * state->sun_right.z + y * state->sun_up.z)),
    };
    return fvec3_normalize(ray);
}
