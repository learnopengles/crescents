#ifndef ECLIPSE_WORLD_LIFE_H
#define ECLIPSE_WORLD_LIFE_H

#include "core/math.h"
#include "core/types.h"
#include "world/garden.h"
#include "world/tree.h"

/* The garden's animals: a few bumblebee queens that forage on its flowers
   and fly home to a nest when it gets very dark, spring azure butterflies
   that settle as the light falls and roost under leaves in the dark, and
   fireflies that rise and flash low round the tree and the shrubs at
   totality. Pure and deterministic: a fixed-seed generator, state allocated
   once, behaviour driven only by the light on the ground (sky_ground_lux,
   world/sky.h), the eye's position and the frame time. Where each number
   comes from is in life.c. */

enum { LIFE_BEES = 4, LIFE_BUTTERFLIES = 3, LIFE_FIREFLIES = 16 };
enum { LIFE_COUNT = LIFE_BEES + LIFE_BUTTERFLIES + LIFE_FIREFLIES };
typedef enum { LIFE_BEE, LIFE_BUTTERFLY, LIFE_FIREFLY } life_kind_t;
/* Animals are numbered bees first, then butterflies, then fireflies. */
static inline life_kind_t life_kind(u32 i) {
    return i < LIFE_BEES ? LIFE_BEE : i < LIFE_BEES + LIFE_BUTTERFLIES ? LIFE_BUTTERFLY : LIFE_FIREFLY;
}

/* Light levels, lux on open ground (sky_ground_lux). Each animal heads in
   once the light has stayed below its level for a moment and comes out
   again only once it has stayed above the higher one for its own lag.
   Bees: during the 2017 eclipse they "ceased flying during complete
   darkness at totality, but flight activity was unaffected by dim light in
   partial phases" (Galen et al. 2019, Ann. Entomol. Soc. Am. 112:20); in
   steady light bumblebees fly down to 1.1 to 5.5 lux, the larger the lower
   (Kapustjanskij et al. 2007, Funct. Ecol.,
   "Bigger is better", abstract). So home only below
   the light just before second contact (about 10 lux; totality is 4 to 10).
   Butterflies answer the sun's warmth, not the light as such: overwintering
   monarchs took flight when cloud cut the sun to a fifth, 745 to 143 W/m^2,
   and clustered again if the shade lasted (Calvert et al. 1992, J. Lepid.
   Soc. 46:97). At one site along the path on 8 April 2024 the low fliers
   had gone shortly after 40% and the last high one at about 75% (Astronomy,
   Sept. 2024, https://www.astronomy.com/observing/studying-natures-eclipse-reactions/).
   A fifth of full sun is 20 klx; they roost at sunset light (1 klx: the
   sky model's sun at the horizon), this side of totality's dark.
   Fireflies: Photinus flashes from 1.2 lux, Photuris at 0.25 (Owens &
   Lewis 2018, Table 1, https://pmc.ncbi.nlm.nih.gov/articles/PMC6262936/);
   P. borealis began 32 minutes after sunset (Lloyd 1966, Coleopterists Bull. 20,
   below), about 1 to 3 lux; Photinus pyralis flashed in the totality of
   2017 at ten sites (Branham & Faust 2019, Entomol. News 128:2). So they
   rise at totality's light and settle as soon as it is plainly back. */
#define LIFE_BEE_HOME_LUX      10.0f
#define LIFE_BEE_OUT_LUX       30.0f
#define LIFE_FLY_SETTLE_LUX    20000.0f
#define LIFE_FLY_ROOST_LUX     1000.0f
#define LIFE_FLY_OUT_LUX       30000.0f
#define LIFE_FIREFLY_START_LUX 8.0f
#define LIFE_FIREFLY_STOP_LUX  30.0f

/* A firefly's flash. Pyractomena borealis: "a single flash estimated to be
   0.30-0.35 seconds in duration at 50 [F] and 0.20-0.25 seconds at 65";
   mean interval 8.4 s at 50 F, 4.2 s at 65 (Lloyd 1966, above,
   https://doi.org/10.5962/p.372369), here
   at 60 F (16 C, a mild April afternoon [est]), interpolated: 0.26 s every 5.6 s.
   Its shape is not published: a sin^2 bump of that length. Its intensity:
   Photinus pyralis, "1/50th to 1/400th the power of a candle", 1/400 the
   most common (Coblentz 1912, Carnegie Inst. Publ. 164), taken as the
   flash's peak intensity, on average over directions: the lantern's
   surface (the mesh's, graphics) emits all round with one Lambertian
   luminance L, flux pi L A, and a convex emitter's mean projected area is
   A / 4 (Cauchy), so a mean intensity of flux / (4 pi): 4 pi / 400 lm.
   (A recent photon count, Silver 2026, Am. J. Phys. 94:520, puts flashes
   two orders of magnitude lower; not used.) */
#define LIFE_FLASH_PEAK_LM  (4.0f * 3.14159265f / 400.0f)
#define LIFE_FLASH_S        0.26f
#define LIFE_FLASH_PERIOD_S 5.6f
/* Its colour: dusk-active fireflies emit yellow (Lall et al. 1980, Science
   210:560). The eastern North American species in the study peak at 551 to 579 nm
   (Hall et al. 2016, Evolution 70:2033). P. borealis's is "amber". A Gaussian band at 575 nm,
   its width (65 nm at half height) an estimate. */
#define LIFE_FLASH_PEAK_NM  575.0f
#define LIFE_FLASH_FWHM_NM  65.0f

/* The relative output of a flash t seconds after it starts, 0..1, peak 1. */
f32 life_flash(f32 t);
/* The lantern's colour of unit luminance, linear Rec.2020 (the scene's
   primaries): the band above through the CIE 1931 observer. */
void life_lantern_colour(f32 out[3]);

/* The lantern: the last abdominal segments, which stand out past the
   elytra, an ellipsoid of these radii about this point of the body's frame
   (mm; +z the head, +y the back). It emits with one Lambertian luminance
   L = flux / (pi area) all over, so towards a unit direction d its
   intensity is L times its projected area there
   (pi a b c |(d.x / a, d.y / b, d.z / c)|), and on average over directions
   flux / (4 pi), Coblentz's intensity (Cauchy's mean projected area). */
#define LIFE_LANTERN_AT_MM    { 0.0f, -0.45f, -7.1f }
#define LIFE_LANTERN_RADII_MM { 1.8f, 1.0f, 1.7f }
f32 life_lantern_luminance(void);    /* smooth ellipsoid, cd/m^2 at peak */
f32 life_lantern_mesh_luminance(void); /* faceted surface, cd/m^2 at peak */
/* The emitting mesh (metres, body frame), shared with graphics. */
enum {
    LIFE_LANTERN_RINGS = 10,
    LIFE_LANTERN_SEGMENTS = 14,
    LIFE_LANTERN_VERTICES = (LIFE_LANTERN_RINGS + 1) * LIFE_LANTERN_SEGMENTS,
    LIFE_LANTERN_TRIANGLES = 2 * (LIFE_LANTERN_RINGS - 1) * LIFE_LANTERN_SEGMENTS,
};
fvec3 life_lantern_vertex(u32 i);
void life_lantern_triangle(u32 i, u16 out[3]);
/* The unit quaternion (xyzw) of the rotation whose columns are x, y, z. */
void life_basis_quat(fvec3 x, fvec3 y, fvec3 z, f32 q[4]);

/* ---- where they live: from the garden as built ------------------------------ */

/* What a site lies on, for the wind: the wind moves it in the shaders only,
   so an animal sitting there carries the host's own instance data in its
   pose, and its vertex shader poses the host with the host's own function
   (shaders/life.glsl) to move with the point it sits on. NONE: what does
   not move (the ground and the nest). PLANT: a garden instance (including
   a viburnum's still florets), laid out as garden_instance_t: pos_size its
   pos and size, quat, data its seed, sky and sway; wind its draw's kind
   (garden_kind_t) and 1 for a lawn flower's head, which rides on its stem
   (graphics/garden.c). TREE: one of the cherry's flowers, as
   tree_instance_t: data its branch, attach_u, seed and sky; wind 0, 0 (a
   flower, to shaders/wind.glsl). WOOD: the tree's bark: data its branch and
   arc fraction (tree_wood_vertex_t). */
typedef enum { LIFE_HOST_NONE, LIFE_HOST_PLANT, LIFE_HOST_TREE, LIFE_HOST_WOOD } life_host_kind_t;
typedef struct {
    f32 pos_size[4];
    f32 quat[4];
    f32 data[4];
    f32 kind;    /* life_host_kind_t */
    f32 wind[2];
} life_host_t;

typedef enum { LIFE_FLOWER_CHERRY, LIFE_FLOWER_VIBURNUM, LIFE_FLOWER_AZALEA, LIFE_FLOWER_LAWN } life_flower_kind_t;
typedef struct {
    fvec3       pos;  /* contact on the mesh; the body sits above it */
    fvec3       face; /* unit: the way it faces; insects land along it */
    u32         kind; /* life_flower_kind_t */
    life_host_t host;
} life_flower_t;

/* A leaf a butterfly basks on (on top, `up` its upper face) or roosts under
   (below, hanging), or a firefly rests on. `along`: unit, along the leaf
   from its stalk to its tip. */
typedef struct {
    fvec3       pos, up, along;
    life_host_t host;
} life_perch_t;

/* A piece of the tree's wood low enough to meet a flight: a capsule. */
typedef struct {
    fvec3 a, b;
    f32   radius;
} life_wood_t;

#define LIFE_MAX_FLOWERS 96
#define LIFE_MAX_PERCHES 48
#define LIFE_MAX_ROOSTS  24
#define LIFE_MAX_WOOD    256
#define LIFE_MAX_RESTS   32
typedef struct {
    life_flower_t flowers[LIFE_MAX_FLOWERS]; u32 flower_count;
    life_perch_t  perches[LIFE_MAX_PERCHES]; u32 perch_count; /* sunny upper leaves of the shrubs */
    life_perch_t  roosts[LIFE_MAX_ROOSTS];   u32 roost_count; /* undersides of shrub leaves */
    life_perch_t  rests[LIFE_MAX_RESTS];     u32 rest_count;  /* a firefly's day: on the trunk's bark */
    life_wood_t   wood[LIFE_MAX_WOOD];       u32 wood_count;
    fvec3         shrub_centres[GARDEN_SHRUB_COUNT], wood_lo, wood_hi; /* cached in life_init */
    fvec3         nest;     /* the bees' entrance, on the ground */
    fvec3         nest_out; /* unit, horizontal: the way out of it */
} life_sites_t;

/* Picks the sites from the garden and the tree as built (deterministic).
   Returns the scratch's peak use; the scratch is given back. */
size_t life_sites_build(life_sites_t *out, const garden_t *g, const tree_t *tree, arena_t *scratch);

/* ---- the animals ------------------------------------------------------------ */

/* What graphics draws of one animal, 112 bytes (its uniform layout). Local
   frame: +z the way the head points, +y its back, +x = y x z. pos and
   quat are in the still air's garden; the wind moves the animal with
   `host` by `perched`: 1 while it sits on it, easing to 0 over its last
   approach and its first few centimetres away, so that it touches down
   on the host's moving point and leaves from it without a jump. */
typedef struct {
    f32 pos[3];
    f32 scale;   /* 0: not drawn (a bee in its nest) */
    f32 quat[4]; /* xyzw, local to world */
    f32 wings;   /* bee, firefly: 0 folded .. 1 in flight; butterfly: each wing's
                    angle up from the body's horizontal plane, radians */
    f32 lantern; /* firefly: its flash, life_flash's output (0 dark) */
    f32 seed;    /* uniform in [0, 1), for its looks */
    f32 displaying; /* firefly in its flashing state, including the interval between pulses */
    life_host_t host;
    f32 perched; /* 0..1 */
} life_pose_t;

typedef struct life_animal life_animal_t;
typedef struct {
    life_sites_t   sites;
    life_animal_t *animals; /* LIFE_COUNT, from the arena */
    life_pose_t    poses[LIFE_COUNT];
    u32            rng;
    f32            time;
} life_t;

void life_init(life_t *l, const life_sites_t *sites, arena_t *arena);
/* Advances by dt_s (substepped; a long frame cannot fling anything) under
   `lux` on open ground, keeping clear of the eye; updates `poses`. */
void life_step(life_t *l, f32 lux, fvec3 eye, f32 dt_s);

/* For tests: where animal i is and whether it is home (a bee in its nest,
   a butterfly hanging at its roost, a firefly at rest). */
fvec3 life_position(const life_t *l, u32 i);
bool  life_home(const life_t *l, u32 i);
bool  life_open_flight(const life_t *l, u32 i); /* outside a site's approach or departure */

#endif
