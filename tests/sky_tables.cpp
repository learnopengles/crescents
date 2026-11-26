// Offline evaluation of the actual sky fragment shaders, using Clang's GLSL-like
// vector types. Only the texture formats, samplers and uniform bindings live here.
extern "C" {
#include "world/sky.h"
}
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
using std::abs;
using std::exp;
using vec2  = float __attribute__((ext_vector_type(2)));
using vec3  = float __attribute__((ext_vector_type(3)));
using vec4  = float __attribute__((ext_vector_type(4)));
using ivec2 = int __attribute__((ext_vector_type(2)));
using ivec3 = int __attribute__((ext_vector_type(3)));
using half4 = _Float16 __attribute__((ext_vector_type(4)));

static float dot(vec2 a, vec2 b) {
    return a.x * b.x + a.y * b.y;
}
static float dot(vec3 a, vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
template <class V> static float length(V a) {
    return sqrtf(dot(a, a));
}
static vec3 normalize(vec3 a) {
    return a / length(a);
}
static float sign(float a) {
    return (a > 0) - (a < 0);
}
static float atan(float y, float x) {
    return atan2f(y, x);
}
static vec3 exp(vec3 a) {
    return { expf(a.x), expf(a.y), expf(a.z) };
}
template <class T> static T min(T a, T b) {
    return a < b ? a : b;
}
template <class T> static T max(T a, T b) {
    return a > b ? a : b;
}
static vec3 max(vec3 a, float b) {
    return max(a, (vec3)b);
}
template <class T> static T clamp(T x, float a, float b) {
    return min(max(x, (T)a), (T)b);
}
template<class T> static T smoothstep(T a, T b, T x) {
    T t = clamp((x - a) / (b - a), 0, 1);
    return t * t * (3 - 2 * t);
}
template <class T, class U> static T mix(T a, T b, U u) {
    return a + (b - a) * u;
}
static vec3 mix(vec3 a, vec3 b, ivec3 u) {
    return u ? b : a;
}
static ivec3 greaterThan(vec3 a, vec3 b) {
    return a > b;
}
static vec3 step(vec3 edge, vec3 x) {
    return (x >= edge) ? (vec3)1 : (vec3)0;
}

static vec4 rgba16(vec4 v) {
    return __builtin_convertvector(__builtin_convertvector(v, half4), vec4);
}

struct Texture {
    int  w, h;
    bool half, wrap;
    vec4 (*shade)(vec2);
    vec4 *pixels;
    bool *valid;
    void setup(int width, int height, vec4 (*fn)(vec2), bool half_storage, bool wrap_x = false) {
        w      = width;
        h      = height;
        shade  = fn;
        half   = half_storage;
        wrap   = wrap_x;
        pixels = (vec4 *)calloc(w * h, sizeof(*pixels));
        valid  = (bool *)calloc(w * h, sizeof(*valid));
        if (!pixels || !valid)
            abort();
    }
    void reset() {
        memset(valid, 0, w * h * sizeof(*valid));
    }
    vec4 at(int x, int y) {
        x     = wrap ? (x + w) % w : min(max(x, 0), w - 1);
        y     = min(max(y, 0), h - 1);
        int i = y * w + x;
        if (!valid[i]) {
            vec4 value = shade({ x + .5f, y + .5f });
            pixels[i]  = half ? rgba16(value) : value;
            valid[i]   = true;
        }
        return pixels[i];
    }
};
static Texture transmittance_tex, multiscatter_tex, parts_tex, gather_tex, sky_view_tex, rings_tex;
static vec4 texelFetch(Texture &t, ivec2 p, int) {
    return t.at(p.x, p.y);
}
static vec4 textureLod(Texture &t, vec2 uv, float) {
    vec2 p = uv * vec2{ (float)t.w, (float)t.h } - .5f;
    int  x = (int)floorf(p.x), y = (int)floorf(p.y);
    return mix(mix(t.at(x, y), t.at(x + 1, y), p.x - x),
               mix(t.at(x, y + 1), t.at(x + 1, y + 1), p.x - x), p.y - y);
}
static vec2 v2(float x, float y) {
    return { x, y };
}
static vec3 v3(float x, float y, float z) {
    return { x, y, z };
}
static vec3 v3(float x) {
    return x;
}
static vec4 v4(vec3 v, float w) {
    return { v.x, v.y, v.z, w };
}
static vec4 v4(float x, vec3 v) {
    return { x, v.x, v.y, v.z };
}
static ivec2 i2(vec2 v) {
    return __builtin_convertvector(v, ivec2);
}
static ivec2 i2(int x, int y) {
    return { x, y };
}
#define sampler2D(tex, smp) tex
#define vec2(...) v2(__VA_ARGS__)
#define vec3(...) v3(__VA_ARGS__)
#define vec4(...) v4(__VA_ARGS__)
#define ivec2(...) i2(__VA_ARGS__)
// The host integrates the outer corona before rounding to shader precision.
using dvec3 = double __attribute__((ext_vector_type(3)));
static constexpr dvec3 corona_coeff = SKY_CORONA_COEFFICIENTS;
#include "sky_host.inc"
#undef vec2
#undef vec3
#undef vec4
#undef ivec2

static void setup() {
    vec3 r = SKY_RAYLEIGH_SCATTERING_PER_KM, ms = SKY_MIE_SCATTERING_PER_KM,
         me = SKY_MIE_EXTINCTION_PER_KM;
    vec3 oz = SKY_OZONE_ABSORPTION_PER_KM, white = SKY_SOLAR_WHITE;
    rayleigh       = v4(r, SKY_RAYLEIGH_SCALE_HEIGHT_KM);
    mie_scattering = v4(ms, SKY_MIE_SCALE_HEIGHT_KM);
    mie_extinction = v4(me, SKY_MIE_PHASE_G);
    ozone          = v4(oz, SKY_OZONE_CENTRE_KM);
    planet         = { SKY_GROUND_RADIUS_KM, SKY_TOP_RADIUS_KM, SKY_OBSERVER_ALTITUDE_KM,
                       SKY_OZONE_HALF_WIDTH_KM };
    solar          = v4(white * (SKY_SOLAR_ILLUMINANCE_LUX / 1000), SKY_FLOOR_ALBEDO);
    transmittance_tex.setup(SKY_TRANSMITTANCE_SIZE.x, SKY_TRANSMITTANCE_SIZE.y,
                            sky_transmittance_fs::shade, true);
    multiscatter_tex.setup(SKY_MULTISCATTER_SIZE, SKY_MULTISCATTER_SIZE, sky_multiscatter_fs::shade,
                           true);
    parts_tex.setup(SKY_GATHER_SIZE.x + 1, SKY_GATHER_SIZE.y * SKY_SPHERE_DIRECTIONS,
                    sky_gather_parts_fs::shade, false);
    gather_tex.setup(SKY_GATHER_SIZE.x, SKY_GATHER_SIZE.y, sky_gather_fs::shade, true);
    sky_view_tex.setup(SKY_VIEW_SIZE.x, SKY_VIEW_SIZE.y, sky_view_fs::shade, true, true);
    rings_tex.setup(SKY_FRAME_RINGS, 2, sky_rings_fs::shade, false);
}
static vec3 vector(fvec3 v) {
    return { v.x, v.y, v.z };
}
static void set_sun(const eclipse_state_t &s) {
    sun       = v4(vector(s.sun_dir), s.km_per_disc_unit);
    sun_right = v4(vector(s.sun_right), s.moon_ratio);
    sun_up    = v4(vector(s.sun_up), 1);
    float samples[ECLIPSE_FLUX_TABLE_SIZE][4];
    eclipse_flux_table(s.moon_ratio, samples);
    static_assert(sizeof(samples) == sizeof(flux), "photospheric lookup size");
    memcpy(flux, samples, sizeof(flux));
    parts_tex.reset();
    gather_tex.reset();
}
static const vec3 weights = { .2126f, .7152f, .0722f };
static vec3 frame_ground(const eclipse_state_t &s) {
    moon         = { float(s.moon_x), float(s.moon_y), sky_corona_beam_share(s.moon_ratio), 0 };
    visible_flux = { s.direct_flux_rgb[0], s.direct_flux_rgb[1], s.direct_flux_rgb[2], 0 };
    sky_view_tex.reset();
    rings_tex.reset();
    vec3 fill = rgba16(sky_frame_fs::shade({ .5f, .5f })).rgb;
    vec3 beam = rgba16(sky_frame_fs::shade({ 2.5f, .5f })).rgb;
    return 1000 * (fill + max(s.sun_dir.y, 0.f) * beam);
}

// On each half of the central line, take the aperture and position angle at
// this solar elevation. For twilight continue the limiting observer's frame.
static eclipse_state_t knot(float mu, bool east) {
    float lo = east ? .5f : 0.f, hi = east ? 1.f : .5f;
    for (int i = 0; i < 30; i++) {
        float           mid = (lo + hi) / 2;
        eclipse_place_t p   = eclipse_place_from_path(mid);
        if ((sin(p.max_altitude) < mu) != east)
            lo = mid;
        else
            hi = mid;
    }
    eclipse_place_t p = eclipse_place_from_path((lo + hi) / 2);
    eclipse_state_t s = eclipse_state_for_place(.475f, &p);
    // The direction of the shadow is taken from the actual local eclipse.
    // At the overhead endpoint retain the limiting horizontal azimuth.
    float h = sqrtf(1 - mu * mu), az = atan2f(s.sun_dir.x, s.sun_dir.z);
    s.sun_dir   = { sinf(az) * h, mu, cosf(az) * h };
    s.sun_right = { -cosf(az), 0, sinf(az) };
    s.sun_up    = { -mu * sinf(az), h, -mu * cosf(az) };
    return s;
}

// Sample one radial cut. Its residual is the light entering the shadow
// from the surrounding air after subtracting the locally visible daylight.
static vec3 cut(eclipse_state_t s, double q, vec2 axis) {
    s.separation    = q * (s.moon_ratio - 1);
    s.moon_x        = s.separation * axis.x;
    s.moon_y        = s.separation * axis.y;
    const float u[] = ECLIPSE_LIMB_U_RGB, v[] = ECLIPSE_LIMB_V_RGB;
    for (int c = 0; c < 3; c++)
        s.direct_flux_rgb[c] = eclipse_visible_flux(s.separation, s.moon_ratio, u[c], v[c]);
    return frame_ground(s);
}

// Lost disc areas in the fading outer corona. With t = 1/sqrt(r),
// the radial integral from one solar radius to infinity has finite limits.
static double corona_tail() {
    constexpr int steps = 8192;
    double sum = 0;
    for (int i = 0; i < steps; i++) {
        double t = (i + 0.5) / steps, r = 1 / (t*t);
        sum += 4 * r*r / t * baumbach(r) * (1 - corona_fade(r));
    }
    return sum / steps;
}

} // namespace

extern "C" void sky_ground_table() {
    setup();
    const float heights[] = { -.31f, -.22f, -.20f, -.19f, -.18f, -.17f, -.16f, -.15f,  -.14f, -.13f,
                              -.12f, -.10f, -.08f, -.06f, -.04f, -.03f, -.02f, -.012f, 0,     .025f,
                              .06f,  .12f,  .20f,  .40f,  .57f,  .75f,  .94f,  1 };
    printf("/* Ground light inputs %s. Generated by make -C tests ground-light. */\n",
           GROUND_INPUTS);
    for (float mu : heights) {
        vec3  clear  = 0;
        float centre = 0, edge = 0, tilt = 0, outer = 0;
        for (int arm = 0; arm < 2; arm++) {
            eclipse_state_t s = knot(min(mu, .999999f), arm != 0);
            set_sun(s);
            vec2 axis = vec2{ float(s.moon_x), float(s.moon_y) } / float(s.separation);
            // With the Moon far off the disc no sampled air column is eclipsed.
            vec3 day  = cut(s, 1e8, axis);
            clear    += day * weights / 2;
            centre   += dot(cut(s, 0, axis), weights) / 2;
            for (int j = 0; j < 2; j++) {
                float radius = j ? 1.5f : 1.f;
                float pos    = dot(cut(s, radius, axis), weights),
                      neg    = dot(cut(s, radius, -axis), weights);
                // Local flux cancels in the difference between opposite cuts.
                if (j)
                    outer += (pos - neg) / (4 * axis.y);
                else {
                    edge += (pos + neg) / 4;
                    tilt += (pos - neg) / (4 * axis.y);
                }
            }
        }
        printf("    { %#.5gf, { %#.5gf, %#.5gf, %#.5gf }, %#.5gf, %#.5gf, %#.5gf, %#.5gf },\n",
               double(mu), double(clear.x), double(clear.y), double(clear.z), double(centre),
               double(edge), double(tilt), double(outer));
    }
}

extern "C" void sky_page(const eclipse_state_t *state) {
    setup();
    set_sun(*state);
    vec3 ground = frame_ground(*state),
         zenith = 1000 * sky_view_luminance(vec3{ 0, 1, 0 }, sun.xyz);
    printf("ground_lux %.7g\nanimals_lux %.7g\nzenith_cd_m2 %.7g\nzenith_blue_green %.7g\nmeter_klx %.7g\ncorona_tail %.8f\n",
           double(dot(ground, weights)), double(sky_ground_lux(state)),
           double(dot(zenith, weights)), double(zenith.b / zenith.g),
           double(meter_light(rgba16(sky_frame_fs::shade({.5f,.5f})).rgb)), corona_tail());
}
