#ifndef ECLIPSE_WORLD_SKY_H
#define ECLIPSE_WORLD_SKY_H

#include "world/eclipse.h"

/* Spherical atmosphere with exponential Rayleigh and Mie density profiles
   (Bruneton and Neyret 2008) and a triangular ozone layer. Transmittance
   follows Bruneton and Neyret (2008); multiple scattering follows Hillaire
   (2020), section 5.5. See src/graphics/sky.h for the tables. */
#define SKY_GROUND_RADIUS_KM           6371.0f /* ground sphere radius, km */
#define SKY_TOP_RADIUS_KM              6471.0f /* atmosphere outer radius, km */
#define SKY_RAYLEIGH_SCATTERING_PER_KM { 0.006244f, 0.012395f, 0.029383f } /* linear sRGB at altitude 0, km^-1 */
#define SKY_RAYLEIGH_SCALE_HEIGHT_KM    8.0f /* molecular density scale, km */
#define SKY_MIE_SCATTERING_PER_KM      { 0.046390f, 0.050370f, 0.055919f } /* aerosol scattering at altitude 0, km^-1 */
#define SKY_MIE_EXTINCTION_PER_KM      { 0.047825f, 0.051928f, 0.057648f } /* aerosol extinction at altitude 0, km^-1 */
#define SKY_MIE_SCALE_HEIGHT_KM         1.2f /* aerosol density scale, km */
#define SKY_MIE_PHASE_G                 0.8f /* Cornette-Shanks asymmetry, dimensionless */
#define SKY_OZONE_ABSORPTION_PER_KM    { 0.002619f, 0.001676f, 0.000050f } /* at tent peak, km^-1 */
#define SKY_OZONE_CENTRE_KM             25.0f /* absorption tent centre, km */
#define SKY_OZONE_HALF_WIDTH_KM         15.0f /* density = max(0, 1 - |h - 25| / 15), km */
#define SKY_OBSERVER_ALTITUDE_KM        0.5f /* diorama height above ground sphere, km */
#define SKY_FLOOR_ALBEDO                0.3f /* Lambert haze floor; art choice, dimensionless */
#define SKY_SOLAR_ILLUMINANCE_LUX       133300.0f /* sun-facing surface above atmosphere, lux */
#define SKY_SOLAR_WHITE               { 1.081042f, 0.980665f, 0.952896f } /* linear sRGB sunlight, Rec.709 luminance 1 */
/* Baumbach brightness in millionths of the disc-centre luminance, at radius
   r in solar radii: coefficients of r^-2.5 (dust), r^-7 and r^-17 (electrons). */
#define SKY_CORONA_COEFFICIENTS { 0.0532, 1.425, 2.565 }
/* Disc-integrated mean corona outside the local lunar limb. */
f32 sky_corona_beam_share(f32 moon_ratio);
/* Pogson magnitude -> illuminance: 10^(-0.4 (m + 14.18)) lux. */
#define SKY_MAGNITUDE_LUX_ZERO 14.18f
#define SKY_SOURCE_COUNT 52 /* four planets and 48 BSC entries with V < 2.0 */
typedef struct {
    f32 ra_deg, dec_deg, magnitude;
    f32 rgb[3]; /* linear sRGB, Rec.709 luminance = 1 */
} sky_source_t;
extern const sky_source_t sky_catalogue[SKY_SOURCE_COUNT];
f32 sky_source_illuminance(f32 magnitude);

/* Open horizontal ground, lux, from the CPU reduction of the rendered sky
   and beam in sky.c. Drives the garden animals and the sound's night value. */
#define SKY_NIGHT_LUX 0.0005f /* moonless night floor, USNO Circular 171 */
f32 sky_ground_lux(const eclipse_state_t *e);

#endif
