/* Shared by the sky tables (sky.glsl) and the scene's sky and probe
   (scene.glsl): the atmosphere in kilometres and kilolux, and the sky-view
   mapping; and, for every shader that colours the scene, the colour spaces.
   The tables are described in graphics/sky.h. */

/* ---- colour spaces: no uniforms --------------------------------------------
   The sky model (its tables, the sun, the corona, the planets, the light in
   the frame table) is in linear sRGB primaries. What it hands on is converted
   once, by LINEAR_SRGB_TO_LINEAR_REC2020: surfaces are lit, and the scene
   target holds its colours, in linear Rec.2020 primaries. Exact, from the
   primaries and D65 (CIE xy), without chromatic adaptation; GLSL mat3
   constructors take columns. Every row sums to one, so neutrals stay
   neutral, and the conversion keeps luminance: Rec.709's weights on an sRGB
   value give what REC2020_LUMINANCE gives on its converted value. */
@block colour_spaces
const mat3 LINEAR_SRGB_TO_LINEAR_REC2020 = mat3(
    vec3( 0.627403895935,  0.069097289358,  0.016391438875),
    vec3( 0.329283038378,  0.919540395075,  0.088013307877),
    vec3( 0.043313065687,  0.011362315566,  0.895595253248));
const mat3 LINEAR_REC2020_TO_LINEAR_SRGB = mat3(
    vec3( 1.660491002108, -0.124550474522, -0.018150763355),
    vec3(-0.587641138789,  1.132899897126, -0.100578898008),
    vec3(-0.072849863320, -0.008349422604,  1.118729661363));
const vec3 REC2020_LUMINANCE = vec3(0.2627, 0.6780, 0.0593);
@end

/* ---- sky view (table 4) mapping: no uniforms ------------------------------ */

@block sky_view_map
const float SKY_PI        = 3.14159265358979;
const vec2  SKY_VIEW_SIZE = vec2(256.0, 128.0); /* as in graphics/sky.c */

/* u = 0.5 + (azimuth - sun azimuth) / 2 pi, so the seam is opposite the sun;
   v = 0.5 + 0.5 sign(el) sqrt(|el| / (pi / 2)), el the elevation, with the
   half-texel remap so the zenith and nadir land on the outer rows' centres
   (the horizon stays at v = 0.5, between two rows). Azimuth is measured
   from the world's +z about +y, as atan(x, z). */
vec2 sky_view_uv(vec3 dir, vec3 sun_dir) {
    float az = atan(dir.x, dir.z) - atan(sun_dir.x, sun_dir.z);
    az -= 2.0 * SKY_PI * floor(az / (2.0 * SKY_PI) + 0.5);
    float el = atan(dir.y, length(dir.xz));
    float v  = 0.5 + 0.5 * sign(el) * sqrt(abs(el) / (0.5 * SKY_PI));
    return vec2(0.5 + az / (2.0 * SKY_PI), 0.5 / SKY_VIEW_SIZE.y + v * (1.0 - 1.0 / SKY_VIEW_SIZE.y));
}

vec3 sky_view_dir(vec2 uv, vec3 sun_dir) {
    float az = atan(sun_dir.x, sun_dir.z) + (uv.x - 0.5) * 2.0 * SKY_PI;
    float a  = 2.0 * (uv.y - 0.5 / SKY_VIEW_SIZE.y) / (1.0 - 1.0 / SKY_VIEW_SIZE.y) - 1.0;
    float el = sign(a) * a * a * 0.5 * SKY_PI;
    return vec3(cos(el) * sin(az), sin(el), cos(el) * cos(az));
}
@end

/* Table 4 in kcd/m^2. The including shader declares sky_view_tex and
   sky_view_smp (linear, wraps in u, clamps in v). */
@block sky_view_lookup
vec3 sky_view_luminance(vec3 dir, vec3 sun_dir) {
    return textureLod(sampler2D(sky_view_tex, sky_view_smp), sky_view_uv(dir, sun_dir), 0.0).rgb;
}
@end

/* ---- the table builders' constants (filled from world/sky.h, eclipse.h) --- */

@block sky_uniforms
layout(binding=0) uniform sky_params {
    vec4 rayleigh;       /* rgb: scattering at altitude 0, km^-1; w: scale height, km */
    vec4 mie_scattering; /* rgb: scattering at altitude 0, km^-1; w: scale height, km */
    vec4 mie_extinction; /* rgb: extinction at altitude 0, km^-1; w: Cornette-Shanks g */
    vec4 ozone;          /* rgb: absorption at the tent peak, km^-1; w: tent centre, km */
    vec4 planet;         /* x: ground radius, y: top radius, z: observer altitude, w: ozone tent half width (km) */
    vec4 solar;          /* rgb: E0, klx; w: floor albedo */
    vec4 sun;            /* xyz: s; w: km per disc unit */
    vec4 sun_right;      /* xyz: disc +x; w: moon/sun radius ratio k */
    vec4 sun_up;         /* xyz: disc +y; w: 1 with multiple scattering, 0 single only */
    vec4 moon;           /* xy: moon's centre in disc units; z: coronal beam share;
                            w: the solar filter's strength, 0 off to 1 on */
    vec4 visible_flux;   /* rgb: the eclipse state's visible flux; w: the solar filter's
                            exposure times T_sun green */
    vec4 flux[64];       /* eclipse_flux_table, rgb */
};
@end

/* ---- table sizes, as in graphics/sky.c: no uniforms ------------------------ */

@block sky_table_sizes
const vec2  SKY_TRANSMITTANCE_SIZE = vec2(256.0, 64.0);
const float SKY_MULTISCATTER_SIZE  = 32.0;
const vec2  SKY_GATHER_SIZE        = vec2(64.0, 16.0);
const float SKY_GATHER_MAX_RHO_KM  = 4500.0; /* rho = 4500 x^2 */
const float SKY_GATHER_MAX_H_KM    = 60.0;   /* h = 60 y^2 */
const int   SKY_SPHERE_DIRECTIONS  = 64;     /* Fibonacci directions for tables 2 and 3 */
const int   SKY_FRAME_RINGS        = 32;     /* table 5's sky, per hemisphere: rings */
const int   SKY_FRAME_AZIMUTHS     = 64;     /* and directions per ring */
@end

/* ---- the exposure meter: no uniforms ---------------------------------------
   e (klx), the light the exposure follows (sky.glsl, sky_frame_fs) and the
   tone map's dark-end lift fades in by (scene.glsl, tonemap_fs): the sky's
   illuminance on a surface facing up, table 5's texel 0 (linear sRGB), times
   the fixed daylight calibration. At mid-eclipse sun height the meter
   reads 92.2 klx in full light and 0.0341 klx at mid-totality. */
@block meter
const float METER_SKY_GAIN = 7.86;
/* The tone map's dark-end lift fades in, smoothly in log e, from a tenth of
   daylight (about 87% eclipsed at the reference place, nine minutes before
   totality) to the light at second contact (0.07749 klx there), and stays full
   through totality. Over those seven stops it adds less, per stop the light
   falls, than a surface lit by the sky darkens on screen (a third of a stop,
   the exposure following two thirds) for anything down to seven stops under
   middle grey, near black on screen: the scene keeps getting darker as the
   lift comes in. The last minute, in which the light falls three stops,
   gets less than half of it. */
const float LIFT_START_KLX = 10.0;
const float LIFT_FULL_KLX  = 0.07749;

float meter_light(vec3 sky_up) {
    return max(dot(sky_up, vec3(0.2126, 0.7152, 0.0722)) * METER_SKY_GAIN, 1.0e-6);
}
@end

/* ---- the medium and its geometry (needs sky_uniforms) --------------------- */

@block sky_atmosphere
@include_block sky_table_sizes

/* Half-texel remap so a parameter's endpoints land on texel centres. */
float sky_unit_to_uv(float unit, float resolution) {
    return 0.5 / resolution + unit * (1.0 - 1.0 / resolution);
}

float sky_uv_to_unit(float uv, float resolution) {
    return (uv - 0.5 / resolution) / (1.0 - 1.0 / resolution);
}

/* Both roots along unit `dir` of the sphere of `radius` around the planet
   centre; (-1, -1) on a miss. */
vec2 sky_ray_sphere(vec3 origin, vec3 dir, float radius) {
    float r = length(origin);
    float b = dot(origin, dir);
    float discriminant = b * b - (r - radius) * (r + radius);
    if (discriminant < 0.0)
        return vec2(-1.0, -1.0);
    float root = sqrt(discriminant);
    return vec2(-b - root, -b + root);
}

/* Distance from `origin` (on or above the ground) to where the ray leaves
   the atmosphere: the ground if it hits it, else the top. */
float sky_exit(vec3 origin, vec3 dir, out bool ground) {
    vec2 g = sky_ray_sphere(origin, dir, planet.x);
    ground = g.y >= 0.0 && dot(origin, dir) < 0.0;
    return ground ? max(g.x, 0.0) : max(sky_ray_sphere(origin, dir, planet.y).y, 0.0);
}

/* Scattering and extinction at altitude h, km^-1. */
void sky_medium(float h, out vec3 rayleigh_s, out vec3 mie_s, out vec3 extinction) {
    float density_mie = exp(-h / mie_scattering.w);
    rayleigh_s = rayleigh.rgb * exp(-h / rayleigh.w);
    mie_s      = mie_scattering.rgb * density_mie;
    extinction = rayleigh_s + mie_extinction.rgb * density_mie +
                 ozone.rgb * max(0.0, 1.0 - abs(h - ozone.w) / planet.w);
}

/* The integral of the transmittance over a homogeneous step of length dt,
   (1 - exp(-sigma dt)) / sigma, written as dt (1 - e^-x) / x with a series
   below x = 0.1 where the difference would cancel; also returns the step's
   own transmittance. */
vec3 sky_step_integral(vec3 extinction, float dt, out vec3 step_transmittance) {
    vec3 x             = extinction * dt;
    step_transmittance = exp(-x);
    vec3 series = 1.0 - x * (1.0 / 2.0 - x * (1.0 / 6.0 - x * (1.0 / 24.0 - x * (1.0 / 120.0))));
    vec3 exact  = (1.0 - step_transmittance) / max(x, 1.0e-30);
    return dt * mix(series, exact, step(vec3(0.1), x));
}

/* c: cosine between the direction to the sun and the view direction. */
float sky_rayleigh_phase(float c) {
    return (3.0 / (16.0 * SKY_PI)) * (1.0 + c * c);
}

float sky_mie_phase(float c) {
    float g = mie_extinction.w, g2 = g * g;
    float lobe = 1.0 + g2 - 2.0 * g * c;
    return 3.0 * (1.0 - g2) * (1.0 + c * c) / (8.0 * SKY_PI * (2.0 + g2) * lobe * sqrt(lobe));
}

/* Table 1 (Bruneton and Neyret 2008): x = distance to the top remapped from
   [d_min, d_max], y = rho / H; covers rays that escape. */
void sky_transmittance_params(vec2 uv, out float radius, out float mu) {
    float x_mu = sky_uv_to_unit(uv.x, SKY_TRANSMITTANCE_SIZE.x);
    float x_r  = sky_uv_to_unit(uv.y, SKY_TRANSMITTANCE_SIZE.y);
    float big_h = sqrt(planet.y * planet.y - planet.x * planet.x);
    float rho   = big_h * x_r;
    radius      = sqrt(rho * rho + planet.x * planet.x);
    float d_min = planet.y - radius;
    float d_max = rho + big_h;
    float d     = d_min + x_mu * (d_max - d_min);
    mu = d == 0.0 ? 1.0 : (big_h * big_h - rho * rho - d * d) / (2.0 * radius * d);
    mu = clamp(mu, -1.0, 1.0);
}

vec2 sky_transmittance_uv(float radius, float mu) {
    float big_h = sqrt(max(0.0, planet.y * planet.y - planet.x * planet.x));
    float rho   = sqrt(max(0.0, radius * radius - planet.x * planet.x));
    float discriminant = radius * radius * (mu * mu - 1.0) + planet.y * planet.y;
    float d     = max(0.0, -radius * mu + sqrt(max(0.0, discriminant)));
    float d_min = planet.y - radius;
    float d_max = rho + big_h;
    return clamp(vec2(sky_unit_to_uv((d - d_min) / (d_max - d_min), SKY_TRANSMITTANCE_SIZE.x),
                      sky_unit_to_uv(rho / big_h, SKY_TRANSMITTANCE_SIZE.y)),
                 0.0, 1.0);
}

/* The eclipse's visible flux v at `sep` disc units between the moon's and
   the sun's centres, as documented in world/eclipse.h. */
vec3 sky_flux(float sep) {
    float last = float(flux.length() - 1);
    float u = clamp(sqrt(max(sep - (sun_right.w - 1.0), 0.0) / 2.0), 0.0, 1.0);
    float index = u * last;
    int   i = min(int(index), flux.length() - 2);
    return (u * u * u) * mix(flux[i].rgb, flux[i + 1].rgb, index - float(i));
}

/* Separation seen from x, a point `offset` km from the observer. */
float sky_separation(vec3 offset) {
    return length(moon.xy - vec2(dot(offset, sun_right.xyz), dot(offset, sun_up.xyz)) / sun.w);
}

/* Point `i` of SKY_SPHERE_DIRECTIONS spread evenly over the sphere. */
vec3 sky_sphere_direction(int i) {
    float n   = float(SKY_SPHERE_DIRECTIONS);
    float y   = 1.0 - 2.0 * (float(i) + 0.5) / n;
    float phi = float(i) * SKY_PI * (3.0 - sqrt(5.0));
    float s   = sqrt(max(0.0, 1.0 - y * y));
    return vec3(s * cos(phi), y, s * sin(phi));
}
@end

/* Transmittance from radius r towards a direction at cosine mu from the local
   up (table 1); 0 where the ground blocks it. The including shader declares
   transmittance_tex and table_smp. */
@block sky_transmittance_lookup
vec3 sky_transmittance(float r, float mu) {
    float horizon = -sqrt(max(0.0, 1.0 - (planet.x / r) * (planet.x / r)));
    vec3 t = textureLod(sampler2D(transmittance_tex, table_smp), sky_transmittance_uv(r, mu), 0.0).rgb;
    return mu < horizon ? vec3(0.0) : t;
}
@end
