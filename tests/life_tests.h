#ifndef ECLIPSE_TESTS_LIFE_H
#define ECLIPSE_TESTS_LIFE_H

#include "world/eclipse.h"
#include "world/life.h"
#include "world/sky.h"
#include "world/walker.h"

#include <math.h>

/* Set up precise states and routes without exposing the simulation's
   private state or adding test hooks to the browser build. */
#include "../src/world/life.c"

/* Independent ground lux from sky_reference all TRAVEL [PATH], default seed
   and four million paths per channel. The JSON summary gives lux_stderr.
   At the reference place it is 15 lux in daylight, 1.1 at 90%, 0.093 at 99%, and
   0.029 to 0.040 at the four darkest states. The coast errors are 0.022–0.027 lux. */
static void test_life_light(void) {
    tap_begin("garden life: light on the ground");
    eclipse_place_t place = eclipse_place_from_path(eclipse_reference_path());
    eclipse_state_t e0 = eclipse_state_for_place(0.0f, &place), e90 = eclipse_state_for_place(.363636364f, &place);
    eclipse_state_t e99 = eclipse_state_for_place(0.40f, &place), tot = eclipse_state_for_place(0.5f, &place);
    f32 day = sky_ground_lux(&e0), l90 = sky_ground_lux(&e90), l99 = sky_ground_lux(&e99), dark = sky_ground_lux(&tot);
    printf("# lux: 0%% %.0f, 90%% %.0f, 99%% %.0f, totality %.2f\n", (double)day, (double)l90, (double)l99, (double)dark);
    /* Independent backward path integral (sky_reference all), plus horizontal
       beam and corona. The ingress shoulder and unequal contacts can fail
       even when a model reproduces the centre and both daylight endpoints. */
    eclipse_state_t c2 = eclipse_state_for_place(0.475f, &place);
    eclipse_state_t c3 = eclipse_state_for_place(0.525f, &place);
    eclipse_state_t shoulder      = eclipse_state_for_place(.46035263f, &place);
    const f32       paths[]       = { 0.06f, 0.94f };
    const f32       contact_lux[] = { 5.769f, 7.999f }, central_lux[] = { 3.118f, 3.165f };
    bool            low_sun = true;
    for (u32 i = 0; i < 2; i++) {
        eclipse_place_t coast    = eclipse_place_from_path(paths[i]);
        eclipse_state_t contact  = eclipse_state_for_place(.475f, &coast);
        eclipse_state_t centre   = eclipse_state_for_place(.5f, &coast);
        low_sun                 &= fabsf(sky_ground_lux(&contact) / contact_lux[i] - 1) < .05f &&
                                   fabsf(sky_ground_lux(&centre) / central_lux[i] - 1) < .05f;
    }
    TAP_OK(low_sun, "animal light follows independent low-Sun transport on both sides of maximum");
    TAP_OK(fabsf(day/102465 - 1) < 0.03f && fabsf(l90/6858 - 1) < 0.03f &&
           fabsf(l99/506.29f - 1) < 0.03f && fabsf(sky_ground_lux(&shoulder)/52.95f - 1) < 0.05f,
           "open-ground illuminance follows the all-orders reference into the last minute");
    TAP_OK(fabsf(dark / 4.307f - 1) < 0.05f && fabsf(sky_ground_lux(&c2) / 10.036f - 1) < 0.05f &&
               fabsf(sky_ground_lux(&c3) / 8.442f - 1) < 0.08f,
           "centre and both contact light levels follow independent photon paths");
    /* Bees flew on through the partial phases and stopped at totality
       (Galen et al.); fireflies flashed in totality (Branham & Faust). */
    TAP_OK(l99 > LIFE_BEE_OUT_LUX && dark < LIFE_BEE_HOME_LUX && dark < LIFE_FIREFLY_START_LUX && l99 > LIFE_FIREFLY_STOP_LUX,
           "bees forage at 99% and go home at totality; fireflies only at totality");
}

/* Integrate the actual renderer's facing triangles, and compare with the
   closed-form smooth outline used by the point source. */
static f64 life_mesh_projected(const fvec3 areas[LIFE_LANTERN_TRIANGLES], fvec3 d) {
    f64 sum = 0.0;
    for (u32 i = 0; i < LIFE_LANTERN_TRIANGLES; i++)
        sum += fmaxf(0.0f, fvec3_dot(areas[i], d));
    return sum;
}

static f64 life_ellipsoid_projected(fvec3 d) {
    const f32 r[3] = LIFE_LANTERN_RADII_MM;
    /* The length of the three axis-view areas weighted by the direction
       cosines. Radii in mm, with the result converted to m^2. */
    return acos(-1.0) * 1.0e-6 *
           hypot(hypot(r[1] * r[2] * d.x, r[0] * r[2] * d.y), r[0] * r[1] * d.z);
}

static void test_life_lantern(void) {
    tap_begin("garden life: a firefly's flash");
    fvec3 areas[LIFE_LANTERN_TRIANGLES];
    for (u32 i = 0; i < LIFE_LANTERN_TRIANGLES; i++) {
        u16 tri[3];
        life_lantern_triangle(i, tri);
        fvec3 a = life_lantern_vertex(tri[0]), b = life_lantern_vertex(tri[1]), c = life_lantern_vertex(tri[2]);
        areas[i] = fvec3_scale(fvec3_cross(fvec3_sub(b, a), fvec3_sub(c, a)), 0.5f);
    }
    f64 lum = life_lantern_luminance(), mesh_lum = life_lantern_mesh_luminance();
    f64 mesh_mean = 0.0, point_mean = 0.0, lo = 1.0, hi = 1.0;
    enum { N = 1536 };
    /* Equal solid-angle samples, spaced by the golden angle. */
    const f64 golden = acos(-1.0) * (3.0 - sqrt(5.0));
    for (u32 i = 0; i < N; i++) {
        f64 z = 1.0 - (2.0 * i + 1.0) / N, r = sqrt(1.0 - z * z);
        fvec3 d = { (f32)(r * cos(i * golden)), (f32)(r * sin(i * golden)), (f32)z };
        f64 mesh = mesh_lum * life_mesh_projected(areas, d);
        f64 point = lum * life_ellipsoid_projected(d);
        mesh_mean += mesh / N;
        point_mean += point / N;
        lo = fmin(lo, mesh / point);
        hi = fmax(hi, mesh / point);
    }
    fvec3 v = fvec3_normalize((fvec3){ 0.3f, 0.8f, -0.5f });
    f64 mesh = life_mesh_projected(areas, v), point = life_ellipsoid_projected(v);
    f64 ratio = mesh_lum * mesh / (lum * point);
    printf("# lantern %.0f / %.0f cd/m^2 (point / mesh), %.6f / %.6f cd mean\n", lum, mesh_lum, point_mean, mesh_mean);
    printf("# meshes: %.5f vs %.5f mm^2 in test view, %+.3f%% there; sampled directions %+.2f%% to %+.2f%%\n",
           mesh * 1.0e6, point * 1.0e6, (ratio - 1.0) * 100.0, (lo - 1.0) * 100.0, (hi - 1.0) * 100.0);
    TAP_OK(fabs(point_mean * 400.0 - 1.0) < 0.003 && fabs(mesh_mean * 400.0 - 1.0) < 0.003,
           "both lantern representations average Coblentz's 1/400 candle");
    /* The shader's shares are complementary, so the result anywhere in
       the hand-over lies between the two endpoint intensities. */
    TAP_OK(fabs(ratio - 1.0) < 0.005 && lo > 0.98 && hi < 1.02,
           "lantern hand-over differs by under 0.5% in the reference direction and 2% across sampled directions");
}

/* A small garden of sites, placed by hand clear of the solid things. */
static life_sites_t life_test_sites(void) {
    life_sites_t s = { 0 };
    const f32 lawn[6][2] = { { 1.2f, 1.8f }, { 1.6f, 2.4f }, { 3.0f, -0.6f }, { 3.4f, 0.2f }, { 0.9f, -1.4f }, { 4.0f, -1.2f } };
    for (u32 i = 0; i < 6; i++) {
        fvec3 p = { lawn[i][0], garden_height(lawn[i][0], lawn[i][1]) + 0.18f, lawn[i][1] };
        s.flowers[s.flower_count++] = (life_flower_t){ .pos = p, .face = { 0, 1, 0 }, .kind = LIFE_FLOWER_LAWN };
    }
    const garden_shrub_t *white = &GARDEN_SHRUBS[5], *green = &GARDEN_SHRUBS[4], *small = &GARDEN_SHRUBS[6];
    s.flowers[s.flower_count++] =
        (life_flower_t){ .pos = { white->x, garden_height(white->x, white->z) + white->height, white->z },
                         .face = { 0, 1, 0 }, .kind = LIFE_FLOWER_VIBURNUM };
    s.perches[s.perch_count++] =
        (life_perch_t){ .pos = { small->x, garden_height(small->x, small->z) + small->height, small->z },
                        .up = { 0, 1, 0 }, .along = { 1, 0, 0 } };
    for (u32 k = 0; k < 8; k++) { /* round the green shrub's side, half way up */
        f32 a = 2.0f * PI_F32 * (f32)k / 8.0f, r = green->radius * 0.87f;
        fvec3 p = { green->x + r * cosf(a), garden_height(green->x, green->z) + 0.5f * green->height, green->z + r * sinf(a) };
        s.roosts[s.roost_count++] = (life_perch_t){ .pos = p, .up = { 0, 1, 0 }, .along = { -sinf(a), 0, cosf(a) } };
    }
    s.wood[s.wood_count++] = (life_wood_t){ { TREE_BASE_X, 0, TREE_BASE_Z }, { TREE_BASE_X, 1.6f, TREE_BASE_Z }, 0.16f };
    for (u32 k = 0; k < 8; k++) {
        f32 a = 2.0f * PI_F32 * (f32)k / 8.0f;
        fvec3 out = { cosf(a), 0, sinf(a) };
        s.rests[s.rest_count++] = (life_perch_t){ .pos = { TREE_BASE_X + 0.17f * out.x, 0.8f + 0.05f * (f32)k, TREE_BASE_Z + 0.17f * out.z },
                                                  .up = out, .along = { 0, 1, 0 } };
    }
    s.nest     = (fvec3){ 2.4f, garden_height(2.4f, 1.3f), 1.3f };
    s.nest_out = fvec3_normalize((fvec3){ -0.6f, 0, 0.8f });
    return s;
}

/* The animals over light that comes and goes: every bee home and every
   butterfly at its roost within a bounded time of darkness, out again
   once the light is back; meanwhile none leaves the slab, none flies into
   the eye, no firefly rises to a standing eye's height, nothing jumps. */
static void test_life_behaviour(void) {
    tap_begin("garden life: behaviour through the eclipse");
    static u8 backing[64 * 1024];
    arena_t arena;
    arena_init(&arena, backing, sizeof backing);
    static life_t life;
    life_sites_t sites = life_test_sites();
    life_init(&life, &sites, &arena);
    const f32 dt = 1.0f / 30.0f;
    const fvec3 eye = { 1.6f, 0.6f, 2.3f }; /* a low camera, 0.4 m from a flower */
    fvec3 last[LIFE_COUNT];
    for (u32 i = 0; i < LIFE_COUNT; i++)
        last[i] = life_position(&life, i);
    bool inside = true, low = true, clear = true, smooth = true;
    f32 lit = 0.0f, lit_count = 0.0f;
    u32 rng = 12345u;
    f32 lux = 1.0e5f, flip = 0.0f;
    /* 10 s of day, 45 s of totality, 40 s flickering, 120 s of day. */
    for (f32 t = 0.0f; t < 215.0f; t += dt) {
        if (t < 10.0f) lux = 1.0e5f;
        else if (t < 55.0f) lux = 3.0f;
        else if (t < 95.0f) {
            if (t > flip) {
                rng = rng * 1664525u + 1013904223u;
                lux = (rng >> 31) ? 3.0f : 1.0e5f;
                flip = t + 0.3f + 3.7f * (f32)((rng >> 8) & 1023) / 1023.0f;
            }
        } else lux = 1.0e5f;
        life_step(&life, lux, eye, dt);
        bool none_home = true;
        for (u32 i = 0; i < LIFE_COUNT; i++) {
            fvec3 p = life_position(&life, i);
            life_kind_t k = life_kind(i);
            inside &= p.x == p.x && fabsf(p.x) < WORLD_SLAB_HALF_SIZE_M && fabsf(p.z) < WORLD_SLAB_HALF_SIZE_M && p.y < 3.0f &&
                      p.y > garden_height(p.x, p.z) - (k == LIFE_BEE ? 0.05f : 0.005f);
            low &= k != LIFE_FIREFLY || p.y < WALKER_EYE_HEIGHT_M;
            /* (Placed at start without knowing the eye: from a second on.) */
            bool c1 = t < 1.0f || life_home(&life, i) || fvec3_dot(fvec3_sub(p, eye), fvec3_sub(p, eye)) > 0.35f * 0.35f;
            fvec3 d = fvec3_sub(p, last[i]);
            bool s1 = fvec3_dot(d, d) < (3.0f * dt) * (3.0f * dt);
            clear &= c1; smooth &= s1;
            last[i] = p;
            if (k != LIFE_FIREFLY)
                none_home &= !life_home(&life, i);
            if (k == LIFE_FIREFLY && t > 41.0f && t < 55.0f) { /* every one out: lags up to 30 s */
                lit += life.poses[i].lantern;
                lit_count += 1.0f;
            }
        }
        if (t >= 95.0f && none_home)
            break;
    }
    TAP_OK(inside, "no animal leaves the slab, goes below the ground (a bee but into its nest) or above 3 m");
    TAP_OK(low, "no firefly as high as a standing eye: none between a walker and the sun");
    TAP_OK(clear, "none away from home within 0.35 m of the eye");
    TAP_OK(smooth, "none moves more than 3 m/s from one frame to the next");
    /* Lloyd 1966: a 0.26 s flash every 5.6 s; a sin^2 flash holds half its
       length at peak. Flashing fireflies, sampled each frame. */
    f32 duty = 0.26f * 0.5f / 5.6f, mean = lit / fmaxf(lit_count, 1.0f);
    printf("# fireflies' mean output %.4f of peak, %.4f for all flashing\n", (double)mean, (double)duty);
    TAP_OK(mean > 0.85f * duty && mean < 1.15f * duty, "fireflies' time-averaged light: the cited flash and interval, every one flashing");
}

static bool life_test_switched(const life_animal_t *a, const life_animal_t *b) {
    return a->local != b->local || a->guided != b->guided || a->detour != b->detour ||
           a->approaching != b->approaching || a->state != b->state;
}

static f32 life_step_ratio(f32 a, f32 b) {
    return fminf(a, b) / fmaxf(1e-12f, fmaxf(a, b));
}

/* Both neighbouring body steps at every switch, from three flowers to every
   reachable site. At 240 Hz the walker stands over one flower and can block it. */
static void life_test_foraging(const life_sites_t *sites) {
    static life_t life;
    static u8     backing[65536];
    arena_t       arena;
    arena_init(&arena, backing, sizeof backing);
    life_init(&life, sites, &arena);
    for (u32 hz = 30; hz <= 240; hz *= 2)
        for (u32 kind = LIFE_BEE; kind <= LIFE_BUTTERFLY; kind++) {
            f32 dt = 1.f / hz, speed = kind == LIFE_BEE ? BEE_CRUISE_M_S : FLY_CRUISE_M_S;
            f32 ratio[4] = { 1, 1, 1, 1 }, angle[4] = { 0 };
            u32 landed = 0, tested = 0, zeros = 0;
            for (u32 dest = 0; dest < sites->flower_count; dest++)
                for (u32 start = 0; start < 3; start++) {
                    u32 from = start * sites->flower_count / 3;
                    if (from == dest)
                        continue;
                    f32 stand       = kind == LIFE_BEE ? BEE_STAND_M : FLY_STAND_M;
                    life.rng        = 1 + dest * 3 + start;
                    life_animal_t a = { .up = { 0, 1, 0 }, .fwd = { 1, 0, 0 } };
                    land_on_flower(&a, &sites->flowers[from], stand, &life.rng);
                    if (kind == LIFE_BUTTERFLY && a.at.y > FLY_CEILING_M)
                        continue;
                    a.pos = a.at;
                    plan(&life, &a, kind);
                    a.exit  = a.entry;
                    a.local = true;
                    land_on_flower(&a, &sites->flowers[dest], stand, &life.rng);
                    if (kind == LIFE_BUTTERFLY && a.at.y > FLY_CEILING_M)
                        continue;
                    plan(&life, &a, kind);
                    fvec3    eye      = hz == 240 ? fvec3_add(sites->flowers[0].pos, v3(0, .35f, 0))
                                                  : v3(0, -100, 0);
                    fvec3    last     = { 0 };
                    unsigned previous = 0;
                    tested++;
                    for (u32 frame = 0; frame < hz * 25; frame++) {
                        life_animal_t prev = a;
                        if (cruise(&life, &a, kind, a.entry, speed, dt, eye, true)) {
                            landed++;
                            break;
                        }
                        unsigned sw  = (a.local != prev.local) | ((a.guided != prev.guided) << 1) |
                                       ((a.detour != prev.detour) << 2) |
                                       ((a.approaching != prev.approaching) << 3);
                        fvec3    d   = fvec3_sub(a.pos, prev.pos);
                        f32      len = fvec3_length(d), old = fvec3_length(last);
                        if (frame && len == 0)
                            zeros++;
                        for (int i = 0; i < 4; i++)
                            if (frame && ((sw | previous) & (1u << i))) {
                                ratio[i] = fminf(ratio[i], life_step_ratio(old, len));
                                f32 deg =
                                    atan2f(fvec3_length(fvec3_cross(d, last)), fvec3_dot(d, last)) *
                                    180 / PI_F32;
                                angle[i] = fmaxf(angle[i], deg / dt);
                            }
                        previous = sw;
                        last     = d;
                    }
                }
            bool smooth = zeros == 0;
            printf("# %u Hz %s, %u of %u arrivals, rest frames %u; ratio and degrees/s", hz,
                   kind == LIFE_BEE ? "bee" : "butterfly", landed, tested, zeros);
            for (u32 i = 0; i < 4; i++) {
                printf(" %.3f/%.0f", ratio[i], angle[i]);
                if (hz <= 120)
                    smooth &= ratio[i] > .35f && angle[i] < 1400;
            }
            puts("");
            if (hz <= 120)
                smooth &= landed == tested && angle[3] < 850;
            TAP_OK(smooth, "body keeps moving through flight switches and turns into the corridor");
        }
}

/* Move through a departure, a route corner and a flower entry at different
   offsets within a frame. Replay each flight with the timeout expiring on
   the entry frame, then on the following frame. */
static void life_test_landings(void) {
    static u8     backing[64 * 1024];
    static life_t life;
    life_sites_t  sites = life_test_sites();
    arena_t       arena;
    arena_init(&arena, backing, sizeof backing);
    sites.flower_count = 1;
    life_init(&life, &sites, &arena);
    const fvec3 eye = { 0, -100, 0 };
    for (u32 kind = LIFE_BEE; kind <= LIFE_BUTTERFLY; kind++) {
        bool bee = kind == LIFE_BEE, landing = true;
        u32 i = bee ? 0 : LIFE_BEES;
        life_animal_t *a = &life.animals[i];
        for (u32 hz = 30; hz <= 120; hz *= 2) {
            f32 dt = 1.0f / hz, minimum = 1;
            for (u32 offset = 0; offset < 12; offset++) {
                u32 entry_frame = 0;
                for (u32 replay = 0; replay < 3; replay++) {
                    *a = (life_animal_t){
                        .fwd = { 1, 0, 0 }, .up = { 0, 1, 0 }, .state = bee ? BEE_GO : FLY_GO, .site = 0
                    };
                    land_on_flower(a, &sites.flowers[0], bee ? BEE_STAND_M : FLY_STAND_M, &life.rng);
                    plan(&life, a, kind);
                    a->via = fvec3_add(a->entry, v3(.12f, 0, 0));
                    a->exit = fvec3_add(a->via, v3(.08f, 0, .09f));
                    a->pos = fvec3_add(a->exit, v3(.08f + .0031f * offset, 0, 0));
                    a->local = a->detour = a->guided = true;
                    a->vel = v3(-.55f, 0, 0);
                    f32 last = 0;
                    bool switched = false, touched = false, expired = false;
                    for (u32 frame = 1; frame < hz * 3; frame++) {
                        if (replay && frame == entry_frame + replay - 1) {
                            a->t = 25;
                            expired = true;
                        }
                        life_animal_t prev = *a;
                        if (bee)
                            bee_step(&life, i, 1e5f, eye, dt);
                        else
                            fly_step_animal(&life, i, 1e5f, eye, dt);
                        f32 step = fvec3_length(fvec3_sub(a->pos, prev.pos));
                        bool change = life_test_switched(&prev, a);
                        if (a->approaching && !prev.approaching && !replay) entry_frame = frame;
                        if (expired) landing &= a->approaching && a->site == 0;
                        touched = fvec3_length(fvec3_sub(a->pos, a->at)) < 1e-6f;
                        if (touched) {
                            landing &= a->state == (bee ? BEE_WORK : FLY_SIT);
                            break;
                        }
                        landing &= step > 0;
                        if (frame > 1 && (switched || change)) minimum = fminf(minimum, life_step_ratio(step, last));
                        switched = change;
                        last = step;
                    }
                    landing &= touched && entry_frame && (!replay || expired);
                }
            }
            printf("# %s %u Hz phase-switch minimum step ratio %.4f\n", bee ? "bee" : "butterfly", hz, minimum);
            TAP_OK(landing && minimum > .5f, "flight carries its step across phases through the approach timeout");
        }
        a->t = 25;
        a->approaching = a->local = false;
        a->pos = v3(2, 1, 2);
        a->state = bee ? BEE_GO : FLY_GO;
        if (bee)
            bee_step(&life, i, 1e5f, eye, 1.0f / 60);
        else
            fly_step_animal(&life, i, 1e5f, eye, 1.0f / 60);
        TAP_OK(a->t == 0, "a timeout during open flight still replans");
    }
    life_animal_t *bee = &life.animals[1];
    life.animals[0].state = BEE_WORK;
    life.animals[0].site = 0;
    bool searching = bee->state == BEE_GO;
    bee_to_flower(&life, 1, bee, eye);
    for (u32 j = 0; j < 600; j++) {
        bee_step(&life, 1, 1e5f, eye, 1.0f / 60);
        searching &= bee->state == BEE_GO && bee->site < 0;
    }
    life.animals[0].site = -1;
    life.animals[LIFE_BEES].site = -1;
    for (u32 j = 0; j < 180 && bee->site < 0; j++) bee_step(&life, 1, 1e5f, eye, 1.0f / 60);
    TAP_OK(searching && bee->site == 0, "an unassigned bee keeps searching until a flower becomes free");
}

static void test_life_thresholds(void) {
    life_test_landings();
    tap_begin("garden life: light changes during activities");
    static u8 backing[64 * 1024];
    static life_t life;
    arena_t arena;
    life_sites_t sites = life_test_sites();
    const fvec3 eye = { 0, -100, 0 };
    const f32 dt = 0.1f;

    static const struct {
        u32 state, why, next;
        const char *settles;
    } butterfly[] = {
        { FLY_WANDER, WHY_NECTAR, FLY_GO, "a wandering butterfly turns toward a leaf" },
        { FLY_GO, WHY_NECTAR, FLY_GO, "a butterfly travelling to a flower turns toward a leaf" },
        { FLY_SIT, WHY_NECTAR, FLY_GO, "a feeding butterfly leaves its flower for a leaf" },
        { FLY_GO, WHY_BASK, FLY_GO, "a butterfly travelling to bask keeps its leaf and switches to settling" },
        { FLY_SIT, WHY_BASK, FLY_SIT, "a basking butterfly stays and closes its wings" },
    };
    for (u32 c = 0; c < sizeof butterfly / sizeof butterfly[0]; c++) {
        arena_init(&arena, backing, sizeof backing);
        life_init(&life, &sites, &arena);
        u32 i = LIFE_BEES;
        life_animal_t *a = &life.animals[i];
        if (butterfly[c].state != FLY_WANDER)
            fly_land(&life, i, a, butterfly[c].why, eye);
        if (butterfly[c].state == FLY_SIT) {
            a->state = FLY_SIT;
            a->pos = a->at;
            a->exit = a->entry;
            a->local = a->approaching = true;
            a->dwell = 10.0f;
            a->wings = butterfly[c].why == WHY_BASK ? 0.45f : 1.56f;
        }
        a->dim_t = a->notice - 0.5f * dt;
        life_step(&life, 4000.0f, eye, 0.25f * dt);
        bool before = a->state == butterfly[c].state && a->why == butterfly[c].why;
        fvec3 target = a->at;
        f32 wings = a->wings;
        life_step(&life, 4000.0f, eye, dt);
        bool same_leaf = fvec3_length(fvec3_sub(a->at, target)) < 1.0e-5f;
        bool at_leaf = fvec3_length(fvec3_sub(a->at, sites.perches[0].pos)) < 0.01f;
        TAP_OK(before && a->state == butterfly[c].next && a->why == WHY_SETTLE && at_leaf &&
               (same_leaf == (butterfly[c].why == WHY_BASK)) && (a->state != FLY_SIT || a->wings > wings),
               butterfly[c].settles);
    }
    /* The butterflies are now settled; the lower threshold sends each
       from the top of a leaf to its own roost beneath another. */
    for (u32 j = 0; j < 330; j++)
        life_step(&life, 3.0f, eye, dt);
    TAP_OK(life_home(&life, LIFE_BEES), "a settled butterfly goes on to roost as totality falls");

    /* Renewed darkness diverts a returning firefly both before the entry
       and after it has started down the landing corridor. */
    for (u32 c = 0; c < 2; c++) {
        arena_init(&arena, backing, sizeof backing);
        life_init(&life, &sites, &arena);
        const u32 i = 14;
        life_animal_t *a = &life.animals[i];
        ff_plan_rest(&life, a);
        a->state = c ? FF_LAND : FF_RETURN;
        a->local = c != 0;
        a->exit = a->entry;
        a->pos = c ? fvec3_lerp(a->entry, a->at, 0.5f) : fvec3_add(a->entry, (fvec3){ 0, 0.2f, 0 });
        a->dark_t = a->lag - 0.5f * dt;
        life_step(&life, 3.0f, eye, dt);
        TAP_OK(a->state == FF_FLY && life.poses[i].displaying == 1.0f,
               c ? "darkness aborts the final landing of a firefly before it reaches the perch"
                 : "darkness makes a returning firefly display again before it reaches the perch");
    }
}

/* Geometry oracle for open flight. Use the normalized quadratic for the
   shrub and rotated boulder envelopes, the bench box, and the trunk's
   individual capsules. The broad comparisons just skip remote solids. */
typedef struct { fvec3 centre; f32 r, h; } life_test_shrub_t;

static bool life_test_open_clear(fvec3 p, const life_test_shrub_t *shrubs, const life_sites_t *s) {
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        const life_test_shrub_t *sh = &shrubs[i];
        fvec3 v = fvec3_sub(p, sh->centre);
        if (fabsf(v.x) < sh->r && fabsf(v.z) < sh->r && fabsf(v.y) < sh->h &&
            (v.x * v.x + v.z * v.z) / (sh->r * sh->r) + v.y * v.y / (sh->h * sh->h) < 1.0f)
            return false;
    }
    if (p.x > GARDEN_SEAT_X0 - 0.06f && p.x < GARDEN_SEAT_X1 + 0.10f &&
        fabsf(p.z - GARDEN_BENCH_Z) < 0.5f * GARDEN_BENCH_LENGTH_M + 0.08f &&
        p.y > 0 && p.y < GARDEN_BENCH_BACK_Y + 0.03f)
        return false;
    for (u32 i = 0; i < GARDEN_BOULDER_COUNT; i++) {
        const garden_boulder_t *b = &GARDEN_BOULDERS[i];
        f32 x = p.x - b->x, z = p.z - b->z;
        if (fabsf(x) < 0.65f && fabsf(z) < 0.65f && p.y < 0.6f) {
            f32 a = (x * cosf(b->yaw) - z * sinf(b->yaw)) / b->half[0];
            f32 c = (x * sinf(b->yaw) + z * cosf(b->yaw)) / b->half[2];
            f32 y = (p.y - garden_height(b->x, b->z)) / b->half[1] - (1 - 2 * GARDEN_BOULDER_BURIED);
            if (a * a + y * y + c * c < 1.12f * 1.12f)
                return false;
        }
    }
    if (fabsf(p.x - TREE_BASE_X) < 0.65f && fabsf(p.z - TREE_BASE_Z) < 0.65f) {
        for (u32 i = 0; i < s->wood_count; i++) {
            const life_wood_t *w = &s->wood[i];
            if (p.y < fminf(w->a.y, w->b.y) - w->radius || p.y > fmaxf(w->a.y, w->b.y) + w->radius)
                continue;
            fvec3 d = fvec3_sub(w->b, w->a), v = fvec3_sub(p, w->a);
            f32 t = f32_clamp(fvec3_dot(d, v) / fvec3_dot(d, d), 0, 1);
            fvec3 off = fvec3_sub(v, fvec3_scale(d, t));
            if (fvec3_dot(off, off) < w->radius * w->radius)
                return false;
        }
    }
    return true;
}

/* Independent quaternion matrix, to put the emitted vertices and model
   toe tips in the same frame. */
static fvec3 life_test_rotate(const f32 q[4], fvec3 p) {
    f32 x = q[0], y = q[1], z = q[2], w = q[3];
    return (fvec3){
        p.x * (1 - 2 * (y*y + z*z)) + 2 * (p.y * (x*y - z*w) + p.z * (x*z + y*w)),
        p.y * (1 - 2 * (x*x + z*z)) + 2 * (p.x * (x*y + z*w) + p.z * (y*z - x*w)),
        p.z * (1 - 2 * (x*x + y*y)) + 2 * (p.x * (x*z - y*w) + p.y * (y*z + x*w)),
    };
}

static fvec3 life_test_vec(const f32 p[3]) {
    return (fvec3){ p[0], p[1], p[2] };
}

/* Signed distance along the given axis to the triangle's plane. Check
   the projected point against the three oriented edges, independently
   of the barycentric intersection used to build the bark sites. */
static f32 life_test_triangle(fvec3 p, fvec3 axis, fvec3 a, fvec3 b, fvec3 c, f32 weights[3]) {
    fvec3 n = fvec3_cross(fvec3_sub(b, a), fvec3_sub(c, a));
    f32 den = fvec3_dot(n, axis);
    if (fabsf(den) < 1.0e-10f)
        return INFINITY;
    f32 d = fvec3_dot(n, fvec3_sub(a, p)) / den;
    fvec3 q = fvec3_add(p, fvec3_scale(axis, d));
    const fvec3 v[3] = { a, b, c };
    f32 area = fvec3_dot(n, n);
    for (u32 i = 0; i < 3; i++) {
        fvec3 edge = fvec3_sub(v[(i + 1) % 3], v[i]);
        f32 subarea = fvec3_dot(n, fvec3_cross(edge, fvec3_sub(q, v[i])));
        if (subarea < -2.0e-5f * area)
            return INFINITY;
        if (weights)
            weights[(i + 2) % 3] = subarea / area;
    }
    return fabsf(d);
}

static f32 life_test_bark(const tree_wood_mesh_t *wood, fvec3 p, fvec3 axis) {
    f32 best = INFINITY;
    for (u32 i = 0; i < wood->index_count; i += 3) {
        const tree_wood_vertex_t *a = &wood->vertices[wood->indices[i]];
        if (a->branch != 0)
            break;
        const tree_wood_vertex_t *b = &wood->vertices[wood->indices[i + 1]];
        const tree_wood_vertex_t *c = &wood->vertices[wood->indices[i + 2]];
        if (fabsf(p.y - a->pos[1]) > 0.15f)
            continue;
        best = fminf(best, life_test_triangle(p, axis, life_test_vec(a->pos), life_test_vec(b->pos), life_test_vec(c->pos), NULL));
    }
    return best;
}

enum { CONTACT_LEAF, CONTACT_WIDE_LEAF, CONTACT_PETAL, CONTACT_FLORET };

static bool life_test_petal_cover(f32 u, f32 v, bool floret) {
    if (floret) {
        /* garden.glsl: the floret's five-lobed corolla. */
        f32 x = 2.0f * (u - 0.5f), y = 2.2f * (v - 0.5f);
        f32 lobe = fabsf(cosf(2.5f * atan2f(y, x)));
        return hypotf(x, y) <= 0.475f * (1.0f + powf(lobe, 0.6f));
    }
    /* element.glsl: half-width grows as a sine to v=0.6, then
       follows a quarter ellipse. The notch opens over the last tenth. */
    if (v <= 0.0f || v >= 1.0f)
        return false;
    f32 tail = (v - 0.6f) / 0.4f;
    f32 outer = v < 0.6f ? sinf(PI_F32 * v / 1.2f) : sqrtf(1.0f - tail * tail);
    f32 offset = fabsf(2.0f * u - 1.0f);
    return offset <= outer && offset >= fmaxf(0.0f, 2.0f * (v - 0.9f));
}

static f32 life_test_element(fvec3 p, fvec3 axis, const life_host_t *host,
                             const tree_element_vertex_t *mesh, u32 count, u32 coverage) {
    f32 best = INFINITY;
    fvec3 root = life_test_vec(host->pos_size);
    bool petal = coverage == CONTACT_PETAL || coverage == CONTACT_FLORET;
    for (u32 i = 0; i < count; i += 3) {
        fvec3 v[3];
        for (u32 j = 0; j < 3; j++) {
            fvec3 local = life_test_vec(mesh[i + j].pos);
            if (coverage == CONTACT_WIDE_LEAF)
                local.x *= 320.0f / 255.0f;
            v[j] = fvec3_add(root, life_test_rotate(host->quat, fvec3_scale(local, host->pos_size[3])));
        }
        f32 weights[3];
        f32 distance = life_test_triangle(p, axis, v[0], v[1], v[2], petal ? weights : NULL);
        if (petal && isfinite(distance)) {
            f32 u = 0.0f, t = 0.0f;
            for (u32 j = 0; j < 3; j++) {
                u += weights[j] * mesh[i + j].uv[0];
                t += weights[j] * mesh[i + j].uv[1];
            }
            if (!life_test_petal_cover(u, t, coverage == CONTACT_FLORET))
                continue;
        }
        best = fminf(best, distance);
    }
    return best;
}

static void life_test_contacts(const life_sites_t *s, const tree_wood_mesh_t *wood, const life_t *life) {
    tree_element_vertex_t leaf[GARDEN_LEAF_VERTICES], floret[GARDEN_PETAL_VERTICES];
    static tree_element_vertex_t flower[TREE_FLOWER_VERTICES];
    garden_leaf_mesh(leaf);
    garden_petal_mesh(floret);
    tree_flower_mesh(flower);
    f32 bark = 0, feet = 0, leaves = 0, flowers = 0;
    for (u32 i = 0; i < s->rest_count; i++)
        bark = fmaxf(bark, life_test_bark(wood, s->rests[i].pos, s->rests[i].up));
    for (u32 i = LIFE_BEES + LIFE_BUTTERFLIES; i < LIFE_COUNT; i++) {
        const life_pose_t *p = &life->poses[i];
        fvec3 up = life_test_rotate(p->quat, (fvec3){ 0, 1, 0 });
        fvec3 a = fvec3_add(life_test_vec(p->pos), life_test_rotate(p->quat, (fvec3){ -0.0036f, -0.0024f, 0.0018f }));
        fvec3 b = fvec3_add(life_test_vec(p->pos), life_test_rotate(p->quat, (fvec3){  0.0036f, -0.0024f, 0.0018f }));
        if (p->host.kind == LIFE_HOST_WOOD) {
            feet = fmaxf(feet, life_test_bark(wood, a, up));
            feet = fmaxf(feet, life_test_bark(wood, b, up));
        } else {
            feet = fmaxf(feet, life_test_element(a, up, &p->host, leaf, 6, CONTACT_WIDE_LEAF));
            feet = fmaxf(feet, life_test_element(b, up, &p->host, leaf, 6, CONTACT_WIDE_LEAF));
        }
    }
    for (u32 i = 0; i < s->roost_count + s->perch_count; i++) {
        const life_perch_t *p = i < s->roost_count ? &s->roosts[i] : &s->perches[i - s->roost_count];
        leaves = fmaxf(leaves, life_test_element(p->pos, p->up, &p->host, leaf, 6, CONTACT_LEAF));
    }
    for (u32 i = 0; i < s->flower_count; i++) {
        const life_flower_t *f = &s->flowers[i];
        if (f->kind == LIFE_FLOWER_VIBURNUM)
            flowers = fmaxf(flowers, life_test_element(f->pos, f->face, &f->host, floret, GARDEN_PETAL_VERTICES, CONTACT_FLORET));
        else
            flowers = fmaxf(flowers, life_test_element(f->pos, f->face, &f->host,
                flower, TREE_FLOWER_PETAL_VERTICES, CONTACT_PETAL));
    }
    printf("# max contact errors: bark %.3f mm, firefly toe %.3f mm, leaf %.3f mm, flower %.3f mm\n",
           1e3 * bark, 1e3 * feet, 1e3 * leaves, 1e3 * flowers);
    TAP_OK(bark < 0.0002f && feet < 0.00075f, "firefly rests meet the drawn wood and their feet reach the bark and leaves");
    TAP_OK(leaves < 0.0002f && flowers < 0.0002f, "leaf and flower anchors meet the drawn surface, including petal cutouts");
}

/* Check every selected perch by projecting the blockers directly. A point
   4 cm across and more than 25 mm above the perch must be absent in each
   view. A direct sweep has no height map, cell origin, or cell padding. */
static bool life_test_covers(fvec3 p, fvec3 perch, const fvec3 directions[4]) {
    fvec3 d = fvec3_sub(p, perch);
    if (d.y <= 0.025f)
        return false;
    for (u32 i = 0; i < 4; i++)
        if (fabsf(d.x - d.y * directions[i].x) <= 0.04f &&
            fabsf(d.z - d.y * directions[i].z) <= 0.04f)
            return true;
    return false;
}

static void life_test_basking(const life_sites_t *s, const garden_t *g, const tree_t *tree) {
    eclipse_place_t place = eclipse_place_from_path(eclipse_reference_path());
    fvec3 sun = eclipse_state_for_place(0.5f, &place).sun_dir;
    f32 horizontal = hypotf(sun.x, sun.z);
    const fvec3 views[4] = { { 0 }, { 1.428148f * sun.x / horizontal, 0, 1.428148f * sun.z / horizontal },
                           { sun.x / sun.y, 0, sun.z / sun.y },
                           { 0.5773503f * sun.x / horizontal, 0, 0.5773503f * sun.z / horizontal } };
    u32 covered = 0, shrubs = 0;
    f32 lowest_sky = 1.0f;
    for (u32 i = 0; i < s->perch_count; i++) {
        const life_perch_t *perch = &s->perches[i];
        lowest_sky = fminf(lowest_sky, perch->host.data[1]);
        f32 closest = INFINITY;
        u32 shrub = 0;
        for (u32 j = 0; j < GARDEN_SHRUB_COUNT; j++) {
            const garden_shrub_t *sh = &GARDEN_SHRUBS[j];
            f32 dist = hypotf(sh->x - perch->pos.x, sh->z - perch->pos.z) / sh->radius;
            if (dist < closest)
                closest = dist, shrub = j;
        }
        shrubs |= 1u << shrub;
        bool blocked = false;
        for (u32 si = 0; si < g->set_count && !blocked; si++) {
            const garden_set_t *set = &g->sets[si];
            if (!set->shrub)
                continue;
            for (u32 k = set->first; k < set->first + set->count && !blocked; k++) {
                const garden_instance_t *a = &g->instances[k];
                fvec3 p = life_test_vec(a->pos);
                if (set->kind == GARDEN_KIND_LEAF) {
                    /* The blade spans the stalk end (0.3) to the tip (1.3),
                       so its middle lies half between the two. */
                    if (p.y + a->size < perch->pos.y + 0.025f)
                        continue;
                    p = fvec3_add(p, life_test_rotate(a->quat, (fvec3){ 0, 0, 0.8f * a->size }));
                }
                blocked = life_test_covers(p, perch->pos, views);
            }
        }
        const tree_instance_t *sets[] = { tree->blossoms, tree->leaves, tree->buds };
        const u32 counts[] = { tree->blossom_count, tree->leaf_count, tree->bud_count };
        for (u32 j = 0; j < 3 && !blocked; j++)
            for (u32 k = 0; k < counts[j] && !blocked; k++)
                blocked = life_test_covers(life_test_vec(sets[j][k].pos), perch->pos, views);
        covered += blocked;
    }
    u32 count = 0;
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++)
        count += (shrubs >> i) & 1u;
    printf("# %u perches across %u shrubs, minimum sky %.3f, blocked %u\n",
           s->perch_count, count, (double)lowest_sky, covered);
    TAP_OK(s->perch_count == 17 && count >= 3 && lowest_sky >= 0.85f && covered == 0,
           "all basking sites have open sky and sun at the sampled elevations, spread across shrubs");
}

typedef struct {
    fvec3 pos, drawn;
    life_host_t host;
    f32 perched, max_step2;
} life_test_track_t;

/* Start at the recorded boulder stall, including the sub-millimetre
   contact with the avoidance envelope. The bee must get below ground at
   the nest instead of waiting there for another 25-second retry. */
static void life_test_nest_route(life_t *life) {
    life_animal_t saved = life->animals[1];
    u32 rng = life->rng;
    life_animal_t *bee = &life->animals[1];
    const fvec3 eye = { -0.8f, 1.65f, 4.0f };
    *bee = (life_animal_t){ .pos = { 2.946155f, 0.046213f, 0.440209f }, .fwd = { 1, 0, 0 }, .up = { 0, 1, 0 } };
    bee_home(life, bee);
    for (u32 frame = 0; frame < 8 * 60 && !life_home(life, 1); frame++)
        bee_step(life, 1, 3.0f, eye, 1.0f / 60.0f);
    TAP_OK(life_home(life, 1) && fvec3_length(fvec3_sub(bee->pos, life->sites.nest)) < 0.04f &&
           bee->pos.y < life->sites.nest.y, "bee stranded by the boulder reaches the nest without a timeout");
    *bee = saved;
    life->rng = rng;
}

static bool life_test_round_trip(life_t *life, life_animal_t a, u32 kind, fvec3 site) {
    const fvec3 eye = { 0, -100, 0 };
    const f32 dt = 1.0f / 60.0f;
    f32 speed = kind == LIFE_BEE ? 0.8f : kind == LIFE_BUTTERFLY ? 0.9f : 0.35f;
    fvec3 away = fvec3_add(site, (fvec3){ -0.6f, 0.30f, 0.4f });
    away.y = fminf(away.y, FLIGHT[kind].ceiling - 0.01f);
    away = site_entry(&life->sites, away, (fvec3){ 0, 1, 0 }, 0.0f, FLIGHT[kind].ceiling);
    a.pos = away;
    a.local = false;
    plan(life, &a, kind);
    for (u32 frame = 0; frame < 18 * 60; frame++) {
        if (cruise(life, &a, kind, a.entry, speed, dt, eye, true)) {
            if (fvec3_length(fvec3_sub(a.pos, site)) >= 0.01f)
                return false;
            plan_to(&life->sites, &a, kind, away);
            for (u32 depart = 0; depart < 18 * 60; depart++) {
                cruise(life, &a, kind, away, speed, dt, eye, false);
                if (!a.local && fvec3_length(fvec3_sub(a.pos, away)) < 0.04f)
                    return true;
            }
            return false;
        }
    }
    return false;
}

static void life_test_site_routes(life_t *life) {
    const life_sites_t *s = &life->sites;
    const fvec3 eye = { 0, -100, 0 };
    u32 rng = life->rng, covered = 0;
    bool reached = true;
    for (u32 i = 0; i < s->flower_count; i++) {
        const life_flower_t *f = &s->flowers[i];
        u32 bit = 1u << f->kind;
        if (covered & bit)
            continue;
        life_animal_t a = { 0 };
        land_on_flower(&a, f, BEE_STAND_M, &life->rng);
        reached &= life_test_round_trip(life, a, LIFE_BEE, f->pos);
        covered |= bit;
    }
    const life_perch_t *p = &s->perches[0];
    life_animal_t bask = { 0 }, roost = { 0 }, rest = { 0 };
    land_on(&bask, fvec3_add(p->pos, fvec3_scale(p->up, FLY_STAND_M)), &p->host, p->up, p->along, p->up);
    fly_land(life, LIFE_BEES, &roost, WHY_ROOST, eye);
    ff_rest_pose(life, &rest);
    reached &= life_test_round_trip(life, bask, LIFE_BUTTERFLY, p->pos);
    reached &= life_test_round_trip(life, roost, LIFE_BUTTERFLY, s->roosts[0].pos);
    reached &= life_test_round_trip(life, rest, LIFE_FIREFLY, s->rests[0].pos);
    TAP_OK(covered == 15 && reached, "every generated site type supports landing and take-off");
    life->rng = rng;
}

static void test_life_generated_returns(const garden_t *garden, const tree_t *tree, const tree_wood_mesh_t *wood) {
    tap_begin("garden life: repeated departures and arrivals in the generated garden");
    static u8 scratch_backing[8u << 20];
    static u8 life_backing[64 * 1024];
    static life_sites_t sites;
    static life_t life;
    arena_t scratch, life_arena;
    arena_init(&scratch, scratch_backing, sizeof scratch_backing);
    life_sites_build(&sites, garden, tree, &scratch);
    life_test_basking(&sites, garden, tree);

    life_test_shrub_t shrubs[GARDEN_SHRUB_COUNT];
    for (u32 i = 0; i < GARDEN_SHRUB_COUNT; i++) {
        const garden_shrub_t *sh = &GARDEN_SHRUBS[i];
        shrubs[i] = (life_test_shrub_t){ { sh->x, garden_height(sh->x, sh->z), sh->z }, sh->radius, sh->height };
    }
    arena_init(&life_arena, life_backing, sizeof life_backing);
    life_init(&life, &sites, &life_arena);
    life_test_contacts(&sites, wood, &life);
    life_test_nest_route(&life);
    life_test_site_routes(&life);
    life_test_foraging(&sites);
    static life_test_track_t last[LIFE_COUNT];
    fvec3 rest[LIFE_FIREFLIES];
    enum { FF_FIRST = LIFE_BEES + LIFE_BUTTERFLIES, HZ = 60, CYCLES = 2 };
    for (u32 i = 0; i < LIFE_COUNT; i++) {
        last[i] = (life_test_track_t){ .pos = life_position(&life, i), .drawn = life_test_vec(life.poses[i].pos), .host = life.poses[i].host, .perched = life.poses[i].perched };
        if (i >= FF_FIRST)
            rest[i - FF_FIRST] = last[i].pos;
    }
    eclipse_place_t place = eclipse_place_from_path(eclipse_reference_path());
    eclipse_state_t state = eclipse_state_for_place(0.0f, &place);
    f32 day = sky_ground_lux(&state);
    state = eclipse_state_for_place(0.5f, &place);
    f32 dark = sky_ground_lux(&state);
    const fvec3 eye = { -0.8f, 1.65f, 4.0f };
    u32 jumps = 0, intrusions = 0, takeoff_ramps = 0, landing_ramps = 0;
    bool dark_cycle = true, day_cycle = true, carried = true;
    f32 nest_error = INFINITY, bee_error = 0.0f, azure_error = 0.0f, roost_error = 0.0f;
    u32 bee_contacts = 0, azure_contacts = 0, roost_contacts = 0;
    fvec3 lip = fvec3_add(sites.nest, fvec3_scale(sites.nest_out, 0.012f));
    /* At the +z vertex of the modelled rings, interpolate between the
       wobble-scaled 12 and 17 mm radii, at heights 3 and 1.2 mm. */
    f32 rim_scale = 1 - 0.12f * cosf(1.3f);
    f32 rim_y = (3.0f - 1.8f * (12.0f / rim_scale - 12.0f) / 5.0f) * 0.001f;
    tree_element_vertex_t leaf[GARDEN_LEAF_VERTICES];
    garden_leaf_mesh(leaf);
    for (u32 cycle = 0; cycle < CYCLES; cycle++) {
        bool dark_done = false, day_done = false, fireflies_returned = false;
        u32 day_start = (cycle ? 8u : 10u) * HZ, dim_end = day_start + 8 * HZ, dark_end = dim_end + 45 * HZ;
        for (u32 step = 0; step < dark_end + 120 * HZ; step++) {
            f32 lux = step < day_start || step >= dark_end ? day : step < dim_end ? 4000.0f : dark;
            life_step(&life, lux, eye, 1.0f / HZ);
            bool night_states = true, partial_states = true, all_ff_home = true;
            for (u32 i = 0; i < LIFE_COUNT; i++) {
                const life_pose_t *p = &life.poses[i];
                life_test_track_t *prev = &last[i];
                fvec3 now = life_position(&life, i), d = fvec3_sub(now, prev->pos);
                fvec3 drawn = life_test_vec(p->pos), visual = fvec3_sub(drawn, prev->drawn);
                prev->max_step2 = fmaxf(prev->max_step2, fmaxf(fvec3_dot(d, d), fvec3_dot(visual, visual)));
                prev->drawn = drawn;
                if (i < LIFE_BEES && p->scale == 1.0f && p->wings == 0.0f &&
                    fabsf(now.x - lip.x) < 1.0e-6f && fabsf(now.z - lip.z) < 1.0e-6f) {
                    /* The bee's toes end 5.65 mm below the body. */
                    nest_error = fminf(nest_error, fabsf(now.y - lip.y - rim_y - 0.00565f));
                }
                if (i < FF_FIRST && p->perched == 1.0f && prev->perched < 1.0f) {
                    for (u32 j = 0; j < sites.flower_count; j++) {
                        const life_flower_t *flower = &sites.flowers[j];
                        fvec3 off = fvec3_sub(now, flower->pos);
                        if (fvec3_dot(off, off) < 0.01f * 0.01f && memcmp(&p->host, &flower->host, sizeof p->host) == 0) {
                            f32 height = fvec3_dot(off, flower->face);
                            if (i < LIFE_BEES) {
                                bee_contacts++;
                                bee_error = fmaxf(bee_error, fabsf(height - 0.00565f));
                            } else {
                                azure_contacts++;
                                azure_error = fmaxf(azure_error, fabsf(height - 0.0036f));
                            }
                        }
                    }
                }
                if (p->perched > 0.0f && prev->perched > 0.0f)
                    jumps += memcmp(&p->host, &prev->host, sizeof p->host) != 0;
                if (p->perched > 0.0f && p->perched < 1.0f) {
                    takeoff_ramps += p->perched < prev->perched;
                    landing_ramps += p->perched > prev->perched;
                }
                prev->host = p->host;
                prev->perched = p->perched;
                prev->pos = now;
                if (life_open_flight(&life, i))
                    intrusions += !life_test_open_clear(now, shrubs, &sites);
                if (i < FF_FIRST) {
                    bool home = life_home(&life, i);
                    night_states &= home;
                    partial_states &= !home;
                    if (i >= LIFE_BEES && step + 1 == dark_end && home) {
                        fvec3 up = life_test_rotate(p->quat, (fvec3){ 0, 1, 0 });
                        fvec3 toe = fvec3_add(now, life_test_rotate(p->quat, (fvec3){ 0.0029f, -0.0036f, 0.0036f }));
                        roost_error = fmaxf(roost_error, life_test_element(toe, up, &p->host, leaf, 6, CONTACT_WIDE_LEAF));
                        roost_contacts++;
                    }
                } else {
                    night_states &= p->displaying == 1.0f;
                    fvec3 from_rest = fvec3_sub(now, rest[i - FF_FIRST]);
                    bool home = life_home(&life, i) && fvec3_dot(from_rest, from_rest) < 1.0e-8f;
                    all_ff_home &= home;
                    if (step >= dark_end && home)
                        carried &= p->host.kind != LIFE_HOST_NONE && p->perched == 1.0f;
                }
            }
            if (step >= dim_end && step < dark_end)
                dark_done |= night_states;
            if (step >= dark_end && step < dark_end + 50 * HZ)
                fireflies_returned |= all_ff_home;
            if (step >= dark_end && partial_states && all_ff_home) {
                day_done = true;
                printf("# cycle %u all out or at rest %.1f s after light\n", cycle + 1, (double)(step - dark_end) / HZ);
                break;
            }
        }
        dark_cycle &= dark_done;
        day_cycle &= day_done && fireflies_returned;
    }
    const f32 speed[] = { 2.5f, 0.9f, 0.35f }; /* the fastest flight per species, m/s */
    f32 max_step[3] = { 0 };
    bool smooth = true;
    for (u32 i = 0; i < LIFE_COUNT; i++) {
        life_kind_t kind = life_kind(i);
        f32 step = sqrtf(last[i].max_step2);
        max_step[kind] = fmaxf(max_step[kind], step);
        smooth &= step <= 2.0f * speed[kind] / HZ;
    }
    printf("# max steps at 60 Hz: bee %.2f, butterfly %.2f, firefly %.2f cm; open-flight intrusions %u\n",
           100.0 * max_step[0], 100.0 * max_step[1], 100.0 * max_step[2], intrusions);
    TAP_OK(smooth, "every animal stays within its displacement budget across take-offs, open flight and landings");
    TAP_OK(intrusions == 0, "open flight stays outside shrub, trunk, bench and boulder envelopes");
    TAP_OK(dark_cycle, "at every totality all bees and butterflies come home and every firefly displays");
    TAP_OK(day_cycle, "after every totality all bees and butterflies go back out and every firefly returns to its own perch within 50 s");
    TAP_OK(carried && jumps == 0 && takeoff_ramps && landing_ramps,
           "perch weights ramp at both ends of flight and hosts hand over through zero");
    printf("# contact-height samples: nest %.2f mm, azure roost %.2f mm error; %u bee and %u azure flower landings\n",
           1e3 * nest_error, 1e3 * roost_error, bee_contacts, azure_contacts);
    TAP_OK(nest_error < 0.0004f && bee_contacts && azure_contacts && bee_error < 0.0002f && azure_error < 0.0002f &&
           roost_contacts == LIFE_BUTTERFLIES * CYCLES && roost_error < 0.00075f,
           "the nest rim, flower surfaces and leaf undersides meet the insects at toe height");
}

#endif
