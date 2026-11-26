#ifndef ECLIPSE_WORLD_ECLIPSE_H
#define ECLIPSE_WORLD_ECLIPSE_H

#include "core/math.h"
#include "core/arena.h"
#include "core/types.h"

/* The eclipsed sun as the diorama sees it: where the sun and the moon are for
   a slider value, which points of the sun's disc are still visible, and how
   bright each one is. The shadow renderer draws one hard shadow per visible
   disc point; nothing here knows about the GPU.

   DISC COORDINATES. A point on the sun's disc is (x, y) in units of the sun's
   angular radius, so the disc is x*x + y*y <= 1. +x is to the right and +y is
   up for a viewer who faces the sun with a level head.

   WORLD ORIENTATION. North is +z, east is -x, up is +y. For altitude a and
   compass azimuth A (from north through east) the sun direction is
   (-cos a sin A, sin a, cos a cos A).

   The sliders choose a central-line place and a time at that place. */

/* Eclipse Predictions by Fred Espenak, NASA's GSFC:
   https://eclipse.gsfc.nasa.gov/SEbeselm/SEbeselm2001/SE2024Apr08Tbeselm.html
   Polynomials in hours from t0 = 18:00 TDT on 2024-04-08; Delta T = 70.6 s.
   x, y, l1, l2 in Earth equatorial radii; d and mu in degrees.
   mu is the EPHEMERIS hour angle: subtract sidereal rotation through Delta T
   before using it with terrestrial longitude. WGS84 at observer altitude 0. */
#define ECLIPSE_BESSEL_X  { -0.318157, 0.5117105, 0.0000326, -0.0000085 }
#define ECLIPSE_BESSEL_Y  {  0.219747, 0.2709586, -0.0000594, -0.0000047 }
#define ECLIPSE_BESSEL_D  {  7.58620, 0.014844, -0.000002, 0.0 }
#define ECLIPSE_BESSEL_MU { 89.59122, 15.004084, 0.0, 0.0 }
#define ECLIPSE_BESSEL_L1 { 0.535813, 0.0000618, -0.0000128, 0.0 }
#define ECLIPSE_BESSEL_L2 { -0.010274, 0.0000615, -0.0000127, 0.0 }
/* Tangents of the outer and inner cone half-angles, dimensionless. */
#define ECLIPSE_TAN_F1 0.0046683
#define ECLIPSE_TAN_F2 0.0046450
#define ECLIPSE_DELTA_T_S 70.6
#define ECLIPSE_T0_S 64800.0
#define ECLIPSE_DATE_JD 2460408.5 /* 2024-04-08 00:00 UT */
#define ECLIPSE_WGS84_FLATTENING (1.0 / 298.257223563)
#define ECLIPSE_SIDEREAL_DEG_PER_S (360.98564736629 / 86400.0)
/* Reference place for calibration and tests, on the central line at maximum
   at 19:15:41 UT (Path 0.800656319). */
#define ECLIPSE_REFERENCE_MAX_UT_S (19.0 * 3600.0 + 15.0 * 60.0 + 41.0)
/* Starting place on the central line at 45.5 degrees north, with maximum
   at 19:30:31 UT. */
#define ECLIPSE_START_MAX_UT_S 70231.0
#define ECLIPSE_SUN_TAN_RADIUS    0.00465052f /* tan of the sun's angular radius (0.2665 degrees) */

/* Limb darkening I(mu)/I(1) = 1 - U(1 - mu) - V(1 - mu^2), mu = sqrt(1 - r^2).
   The green-channel coefficients use wavelength interpolation of the solar
   limb-darkening coefficients in Allen's Astrophysical Quantities, 4th ed.,
   p. 355. */
#define ECLIPSE_LIMB_U 0.931600f
#define ECLIPSE_LIMB_V (-0.229600f)
/* Limb-darkening coefficients for linear sRGB, from the same table. */
#define ECLIPSE_LIMB_U_RGB { 0.844675f, 0.931600f, 0.979600f }
#define ECLIPSE_LIMB_V_RGB { -0.227645f, -0.229600f, -0.154400f }
#define ECLIPSE_EARTH_EQUATORIAL_KM 6378.137 /* WGS84 */
#define ECLIPSE_FLUX_TABLE_SIZE 64

/* Up to this value the reference input is obscuration (covered disc area
   divided by total disc area). The rest of the range moves the moon's centre linearly from that position to the sun's
   centre, through second contact (the diamond ring) into mid-totality. */
#define ECLIPSE_SLIDER_PARTIAL_END 0.99f

/* The Eclipse slider position runs from first to fourth contact. Its two
   halves mirror each other around mid-totality. Measured from either end,
   PARTIAL_END is the fraction of a half at 99% obscuration. SECOND_CONTACT
   is the fraction where totality begins on ingress or ends on egress. */
#define ECLIPSE_TRAVEL_PARTIAL_END    0.80f
#define ECLIPSE_TRAVEL_SECOND_CONTACT 0.95f

/* Angles in radians, longitude east positive; times are UT seconds on Apr 8.
   Contacts are geometric, including when the sun is below the horizon.
   A contact without a bracket around maximum has UT = NAN. */
typedef struct {
    double latitude, longitude;
    double c1_ut, c2_ut, max_ut, c3_ut, c4_ut;
    f32    moon_ratio, km_per_disc_unit, partial_separation;
    double position_angle, max_altitude;
    bool   central_line;
} eclipse_place_t;

/* Central axis intersected with WGS84. p is linear in maximum UT, with the
   two tangent intersections as endpoints. No geographic interpolation. */
eclipse_place_t eclipse_place_from_path(f32 p);
f32 eclipse_path_from_ut(double ut_s);
/* The Path of the central-line place nearest a place (degrees, east
   longitude positive). distance_km, if not NULL, receives the great-circle
   distance between them on a sphere of the equatorial radius. */
f32 eclipse_path_nearest(double latitude_deg, double longitude_deg, double *distance_km);
f32 eclipse_reference_path(void);
f32 eclipse_start_path(void);
/* Site circumstances only. The slider, travel and inverse time maps below
   require a central-line place from eclipse_place_from_path or eclipse_central_at_ut. */
eclipse_place_t eclipse_local_circumstances(double latitude_deg, double longitude_deg);
eclipse_place_t eclipse_central_at_ut(double ut_s);

/* Init-only conservative cover of every above-horizon Path/travel sun,
   including its disc. A ray at distance L needs L * angular_margin metres
   of padding. Storage comes from the caller's fixed scratch arena. */
#define ECLIPSE_SWEEP_GRID_SIZE 32
/* Both endpoints of [-1, 1] belong to the grid. Shared by build and query. */
static inline int eclipse_sweep_cell(f32 v) {
    int c = (int)((v + 1) * (0.5f * ECLIPSE_SWEEP_GRID_SIZE));
    return c < 0 ? 0 : c >= ECLIPSE_SWEEP_GRID_SIZE ? ECLIPSE_SWEEP_GRID_SIZE - 1 : c;
}
typedef struct {
    fvec3 *directions;
    u32 count;
    f32 angular_margin;
    u32 *cell_offsets; /* z-major (direction.x, direction.z), plus one end offset */
} eclipse_sun_sweep_t;
eclipse_sun_sweep_t eclipse_sun_sweep(arena_t *scratch);

typedef struct {
    f32    moon_ratio, km_per_disc_unit;
    double separation;     /* distance between the moon's and sun's centres, disc units */
    double moon_x, moon_y; /* the moon's centre, disc coordinates */
    fvec3 sun_dir, sun_right, sun_up; /* unit vectors: the sun's centre, disc +x, disc +y */
    double ut_s, local_sidereal, latitude; /* sky frame at this travel */
    f32 direct_flux_rgb[3]; /* visible flux clipped by the local horizon */
    f32 obscuration;    /* share of the sun's disc AREA the moon covers, 0..1 */
    f32 visible_flux_rgb[3];   /* limb-darkened light still arriving / uneclipsed light, 0..1 */
} eclipse_state_t;
/* Apparent equinox of date -> west/up/north, the sun's own rotation. */
fvec3 eclipse_equatorial_direction(const eclipse_state_t *state, double ra_deg, double dec_deg);

typedef struct {
    double x, y; /* disc coordinates of a visible point; every sample carries equal light */
} eclipse_sun_sample_t;

/* Share of a unit disc's area covered by a disc of radius `moon_ratio` whose
   centre is `separation` away (exact circle-circle intersection). */
f32 eclipse_obscuration(f32 separation, f32 moon_ratio);

/* Limb-darkened light NOT covered by the moon, divided by whole-disc light.
   Exactly zero inside internal contact and one outside external contact. */
f32 eclipse_visible_flux(double separation, f32 moon_ratio, f32 limb_u, f32 limb_v);

/* For k > 1, entry i uses u = i/(N-1), separation = (k-1) + 2*u*u.
   RGB holds flux divided by u cubed (the limit at zero); alpha is spare.
   Shader lookup: u = clamp(sqrt(max(sep-(k-1), 0)/2), 0, 1), then linear
   interpolation between neighbouring entries, multiplied by u cubed. */
void eclipse_flux_table(f32 moon_ratio, f32 out[ECLIPSE_FLUX_TABLE_SIZE][4]);

/* Obscuration input for the shadow and single-scattering references at a given Path. */
eclipse_state_t eclipse_state_from_slider_at_place(f32 slider, const eclipse_place_t *place);

/* Eclipse slider position at the reference place, in [0, 1] (clamped).
   0 is first contact, 0.5 mid-totality, 1 fourth
   contact. Past 0.5 the moon has crossed the sun's centre and the sun is at its
   later position, so the moon is on the far side of the centre along the track. */
eclipse_state_t eclipse_state_from_travel(f32 travel);
/* App caches the place, so contact solving is done only when Path changes. */
eclipse_state_t eclipse_state_for_place(f32 travel, const eclipse_place_t *place);
/* Eclipse slider position at this UT (seconds on April 8), clamped to first
   and fourth contact. The slider gives extra space to the thin crescent. */
f32 eclipse_travel_for_ut(double ut_s, const eclipse_place_t *place);

/* True when the disc point lies on the sun and outside the moon. */
bool eclipse_point_visible(const eclipse_state_t *state, double x, double y);

/* Writes up to `count` visible points of the disc, each carrying equal
   light (their density follows the limb darkening). They come from a fixed
   low-discrepancy sequence read from *cursor, which is advanced past every
   index looked at; any run of consecutive indices is itself evenly spread
   over the visible part, so a renderer may take a few points per frame and
   continue the sequence. Returns `count` whenever a positive-area crescent
   clears the horizon rule; exceptionally thin horizon segments are sampled
   conditionally on their admitted radial and angular intervals. */
u32 eclipse_sun_samples(const eclipse_state_t *state, u32 *cursor, eclipse_sun_sample_t *out,
                        u32 count);

/* Unit vector from the diorama towards disc point (x, y). */
fvec3 eclipse_disc_direction(const eclipse_state_t *state, double x, double y);

#endif
