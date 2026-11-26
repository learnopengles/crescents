#ifndef ECLIPSE_TESTS_PROPS_TESTS_H
#define ECLIPSE_TESTS_PROPS_TESTS_H

#include "world/garden.h"
#include "core/math.h"

#include <math.h>
#include <string.h>

/* Attribute seams are welded geometrically (one micrometre cells), then
   each undirected edge must occur exactly twice with opposite directions.
   This checks the emitted triangles, independently of the mesh builders. */
typedef struct { i32 p[3]; u32 id; } props_point_t;
typedef struct { u32 a, b, count; i32 direction; } props_edge_t;
enum { PROPS_POINT_SLOTS = 32768, PROPS_EDGE_SLOTS = 65536 };

static u32 props_hash(u32 x) {
    x ^= x >> 16; x *= 0x45d9f3bu;
    x ^= x >> 16; x *= 0x45d9f3bu;
    return x ^ (x >> 16);
}

static double props_volume(const garden_t *g, const garden_part_t *part,
                           props_point_t *points, props_edge_t *edges, u32 *ids, bool *closed) {
    memset(points,0,sizeof(*points)*PROPS_POINT_SLOTS);
    memset(edges,0,sizeof(*edges)*PROPS_EDGE_SLOTS);
    u32 next_id = 1;
    double volume = 0;
    *closed = true;
    for (u32 i = part->first_index; i < part->first_index+part->index_count; i++) {
        u32 vi = g->indices[i];
        const garden_vertex_t *v = &g->vertices[vi];
        i32 p[3];
        for (u32 k = 0; k < 3; k++) p[k] = (i32)lround((double)v->pos[k]*1e6);
        u32 slot = props_hash((u32)p[0] ^ props_hash((u32)p[1]) ^ props_hash((u32)p[2]+17)) & (PROPS_POINT_SLOTS-1);
        while (points[slot].id && memcmp(points[slot].p,p,sizeof p) != 0)
            slot = (slot+1) & (PROPS_POINT_SLOTS-1);
        if (!points[slot].id) {
            memcpy(points[slot].p,p,sizeof p);
            points[slot].id = next_id++;
        }
        ids[vi] = points[slot].id;
    }
    for (u32 i = part->first_index; i < part->first_index+part->index_count; i += 3) {
        const float *p = g->vertices[g->indices[i]].pos;
        const float *q = g->vertices[g->indices[i+1]].pos;
        const float *r = g->vertices[g->indices[i+2]].pos;
        volume += ((double)p[0]*(q[1]*(double)r[2]-q[2]*(double)r[1]) +
                   (double)p[1]*(q[2]*(double)r[0]-q[0]*(double)r[2]) +
                   (double)p[2]*(q[0]*(double)r[1]-q[1]*(double)r[0]))/6;
        for (u32 k = 0; k < 3; k++) {
            u32 a = ids[g->indices[i+k]], b = ids[g->indices[i+(k+1)%3]];
            i32 direction = a < b ? 1 : -1;
            if (a > b) { u32 swap = a; a = b; b = swap; }
            u32 slot = props_hash(a ^ props_hash(b)) & (PROPS_EDGE_SLOTS-1);
            while (edges[slot].count && (edges[slot].a != a || edges[slot].b != b))
                slot = (slot+1) & (PROPS_EDGE_SLOTS-1);
            props_edge_t *edge = &edges[slot];
            edge->a = a; edge->b = b; edge->count++; edge->direction += direction;
            *closed &= a != b;
        }
    }
    for (u32 i = 0; i < PROPS_EDGE_SLOTS; i++)
        if (edges[i].count) *closed &= edges[i].count == 2 && edges[i].direction == 0;
    return volume;
}

/* Double-precision ray/triangle intersections against the actual mesh, with
   no knowledge of the production planes, noise or icosphere subdivision. */
static double props_radius(const garden_t *g, const garden_part_t *part, const fvec3 *local, fvec3 d) {
    for (u32 i = part->first_index; i < part->first_index+part->index_count; i += 3) {
        fvec3 a = local[g->indices[i]], b = local[g->indices[i+1]], c = local[g->indices[i+2]];
        double ux = b.x-(double)a.x, uy = b.y-(double)a.y, uz = b.z-(double)a.z;
        double vx = c.x-(double)a.x, vy = c.y-(double)a.y, vz = c.z-(double)a.z;
        double px = d.y*vz-d.z*vy, py = d.z*vx-d.x*vz, pz = d.x*vy-d.y*vx;
        double det = ux*px+uy*py+uz*pz;
        if (fabs(det) < 1e-12) continue;
        double u = -(a.x*px+a.y*py+a.z*pz)/det;
        if (u < -1e-8 || u > 1+1e-8) continue;
        double qx = -a.y*uz+a.z*uy, qy = -a.z*ux+a.x*uz, qz = -a.x*uy+a.y*ux;
        double v = (d.x*qx+d.y*qy+d.z*qz)/det;
        if (v < -1e-8 || u+v > 1+1e-8) continue;
        double t = (vx*qx+vy*qy+vz*qz)/det;
        if (t > 0) return t;
    }
    return 0;
}

/* Intersect the emitted triangles with a horizontal plane and measure its
   support in sixteen plan directions. This sees the silhouette, including
   rounding and noise, without knowing the cuts or their radial mapping. */
static void props_rock_section(const garden_t *g, const garden_part_t *part,
                               const garden_boulder_t *b, double y, double *support) {
    double cy = cos(b->yaw), sy = sin(b->yaw), pi = acos(-1.0);
    for (u32 j = 0; j < 16; j++) support[j] = -INFINITY;
    for (u32 i = part->first_index; i < part->first_index+part->index_count; i += 3) {
        for (u32 k = 0; k < 3; k++) {
            const float *a = g->vertices[g->indices[i+k]].pos;
            const float *c = g->vertices[g->indices[i+(k+1)%3]].pos;
            if ((a[1] > y) == (c[1] > y)) continue;
            double t = (y-a[1])/(c[1]-(double)a[1]);
            double x = a[0]+t*(c[0]-(double)a[0])-b->x;
            double z = a[2]+t*(c[2]-(double)a[2])-b->z;
            double lx = cy*x-sy*z, lz = sy*x+cy*z;
            for (u32 j = 0; j < 16; j++) {
                double angle = j*pi/8;
                support[j] = fmax(support[j],lx*cos(angle)+lz*sin(angle));
            }
        }
    }
}

/* Side-view ray coverage of emitted triangles, independent of the sweep. */
static bool props_iron_at(const garden_t *g, const garden_part_t *part, double x, double y) {
    x += GARDEN_SEAT_X0;
    for (u32 i = part->first_index; i < part->first_index+part->index_count; i += 3) {
        const float *a = g->vertices[g->indices[i]].pos;
        const float *b = g->vertices[g->indices[i+1]].pos;
        const float *c = g->vertices[g->indices[i+2]].pos;
        double ux = b[0]-(double)a[0], uy = b[1]-(double)a[1];
        double vx = c[0]-(double)a[0], vy = c[1]-(double)a[1];
        double det = ux*vy-uy*vx;
        if (fabs(det) < 1e-14) continue;
        double qx = x-a[0], qy = y-a[1];
        double u = (qx*vy-qy*vx)/det, v = (ux*qy-uy*qx)/det;
        if (u >= 0 && v >= 0 && u+v <= 1) return true;
    }
    return false;
}

/* A raster boundary may be almost horizontal, so compare in all eight
   directions rather than treating a 2 mm normal tolerance as 2 mm in x. */
static bool props_frame_edge(const garden_t *g, const garden_part_t *part, double x, double y) {
    bool inside = false, outside = false;
    for (u32 i = 0; i < 8; i++) {
        double angle = i*acos(-1.0)/4;
        bool hit = props_iron_at(g,part,x+0.002*cos(angle),y+0.002*sin(angle));
        inside |= hit;
        outside |= !hit;
    }
    return inside && outside;
}

/* Independent side-view measurements of the bench's end-frame silhouette,
   sampled at 1400 px/m (pixel centres at x=-0.16, y=0.95). */
static bool props_frame_profile(const garden_t *g, const garden_part_t *part) {
    static const struct { double y; u32 spans; double edge[6]; } rows[] = {
        {0.900,1,{0.511071,0.577500}},
        {0.850,2,{0.481786,0.523929,0.554643,0.588929}},
        {0.750,2,{0.434643,0.478214,0.532500,0.568214}},
        {0.650,2,{0.006786,0.331786,0.506786,0.543214}},
        {0.580,3,{-0.039643,-0.006071,0.071786,0.096071,0.487500,0.526071}},
        {0.540,3,{-0.031786,0.011786,0.063214,0.096786,0.476786,0.516071}},
        {0.480,2,{0.027500,0.061786,0.459643,0.502500}},
        {0.392,1,{-0.047500,0.485357}},
        {0.330,2,{0.001786,0.052500,0.430357,0.481071}},
        {0.250,3,{0.010357,0.058929,0.138214,0.342500,0.428214,0.475357}},
        {0.180,2,{0.023929,0.088214,0.401786,0.471071}},
        {0.080,2,{0.018214,0.058214,0.441071,0.481071}},
        {0.012,2,{-0.081071,0.002500,0.496786,0.580357}},
    };
    bool match = true;
    for (u32 r = 0; r < sizeof rows/sizeof rows[0]; r++) {
        /* Use the centre of the image row nearest the nominal y. */
        double y = 0.95-round((0.95-rows[r].y)*1400)/1400;
        for (u32 j = 0; j < rows[r].spans; j++) {
            double a = rows[r].edge[j*2], b = rows[r].edge[j*2+1];
            match &= props_frame_edge(g,part,a,y) && props_frame_edge(g,part,b,y) &&
                      props_iron_at(g,part,(a+b)*0.5,y);
            if (j) match &= !props_iron_at(g,part,(rows[r].edge[j*2-1]+a)*0.5,y);
        }
    }
    return match;
}

static void test_props(void) {
    tap_begin("garden: props");
    static u8 backing[GARDEN_ARENA_BYTES + 8u*1024u*1024u];
    arena_t arena;
    arena_init(&arena,backing,sizeof backing);
    garden_t g;
    garden_begin(&g,&arena);
    garden_props_build(&g,&arena);
    props_point_t *points = ARENA_NEW_N(&arena,props_point_t,PROPS_POINT_SLOTS);
    props_edge_t *edges = ARENA_NEW_N(&arena,props_edge_t,PROPS_EDGE_SLOTS);
    u32 *ids = ARENA_NEW_N(&arena,u32,g.vertex_count);
    fvec3 *local = ARENA_NEW_N(&arena,fvec3,g.vertex_count);
    const garden_part_t *rock[2] = {0};
    u32 rocks = 0, bench_triangles = 0;
    bool frame_profile = false;
    u32 iron_parts = 0;
    bool receiver = true, clearance = true, topology = true;
    bool footprints = true, buried = true, rounded = true;
    double tops[2] = {0};
    double area = 0, wood_volume = 0;
    double back_bottom = INFINITY, back_top = -INFINITY;
    bool feet = true, iron_faces = true;
    /* The exact circular corner area is independent of the three-segment
       arcs. Their polygonal approximation must stay within two percent. */
    double pi = acos(-1.0), radius = 0.006;
    /* Solve the four-board vertical span analytically, using the specified
       25 mm seat opening, 6 mm gaps and 17/11 degree end tangents. A rounded
       rectangle's vertical support is (h/2-r)cos(a)+(t/2-r)sin(a)+r. */
    double low_angle = 17*pi/180, high_angle = 11*pi/180;
    double rise = 3*(sin(high_angle)-sin(low_angle))/(high_angle-low_angle);
    double cosines = cos(low_angle)+cos(high_angle), sines = sin(low_angle)+sin(high_angle);
    double back_height = (0.86-0.465-rise*0.006 -
        (0.022/2-radius)*sines+radius*cosines-2*radius)/(rise+cosines/2);
    double expected_wood = 1.5*(4*(0.095*0.028-(4-pi)*radius*radius) +
                                      4*(0.022*back_height-(4-pi)*radius*radius));
    for (u32 p = 0; p < g.part_count; p++) {
        const garden_part_t *part = &g.parts[p];
        if (part->material == GARDEN_MAT_WOOD || part->material == GARDEN_MAT_IRON) {
            bench_triangles += part->index_count/3;
            for (u32 i = part->first_index; i < part->first_index+part->index_count; i++) {
                const garden_vertex_t *v = &g.vertices[g.indices[i]];
                clearance &= v->pos[1] >= 0;
                if (part->material == GARDEN_MAT_IRON && v->pos[1] < 0.14f)
                    feet &= v->pos[0] >= GARDEN_SEAT_X0-0.0811f &&
                            v->pos[0] <= GARDEN_SEAT_X1+0.1411f;
                if (part->material == GARDEN_MAT_WOOD && v->pos[1] > GARDEN_SEAT_Y+0.01f) {
                    back_bottom = fmin(back_bottom,v->pos[1]);
                    back_top = fmax(back_top,v->pos[1]);
                }
                bool in_seat = v->pos[0] >= GARDEN_SEAT_X0 && v->pos[0] <= GARDEN_SEAT_X1 &&
                    fabsf(v->pos[2]-GARDEN_BENCH_Z) <= GARDEN_BENCH_LENGTH_M*0.5f;
                bool in_end = part->material == GARDEN_MAT_IRON &&
                    fabsf(fabsf(v->pos[2]-GARDEN_BENCH_Z) - (GARDEN_BENCH_LENGTH_M*0.5f-0.012f)) <= 0.0264f;
                if (in_seat && v->pos[1] > GARDEN_SEAT_Y+0.001f)
                    clearance &= v->pos[0] > GARDEN_SEAT_X1-0.01f || in_end;
            }
        }
        if (part->material == GARDEN_MAT_IRON) {
            bool closed;
            double volume = props_volume(&g,part,points,edges,ids,&closed);
            topology &= closed && volume > 0;
            if (iron_parts++ == 0) /* the end frames; the bolts follow in their own part */
                frame_profile = props_frame_profile(&g,part);
            /* A tight sweep can fold its inside surface even while every
               vertex stays within the footprint. Check actual face winding
               against the independently emitted outward vertex normals. */
            for (u32 i = part->first_index; i < part->first_index+part->index_count; i += 3) {
                const garden_vertex_t *a = &g.vertices[g.indices[i]],
                                      *b = &g.vertices[g.indices[i+1]],
                                      *c = &g.vertices[g.indices[i+2]];
                fvec3 ab = {b->pos[0]-a->pos[0],b->pos[1]-a->pos[1],b->pos[2]-a->pos[2]};
                fvec3 ac = {c->pos[0]-a->pos[0],c->pos[1]-a->pos[1],c->pos[2]-a->pos[2]};
                fvec3 normal = {a->normal[0]+b->normal[0]+c->normal[0],
                                a->normal[1]+b->normal[1]+c->normal[1],
                                a->normal[2]+b->normal[2]+c->normal[2]};
                iron_faces &= fvec3_dot(fvec3_cross(ab,ac),normal) >= -1e-10f;
            }
        }
        if (part->material == GARDEN_MAT_WOOD) {
            bool closed;
            wood_volume = props_volume(&g,part,points,edges,ids,&closed);
            topology &= closed && wood_volume > 0;
            /* Check each connected slat's signed volume as well as the sum. */
            double slat_volumes[8] = {0};
            float slat_params[8] = {0};
            u32 slats = 0;
            for (u32 i = part->first_index; i < part->first_index+part->index_count; i += 3) {
                const garden_vertex_t *a = &g.vertices[g.indices[i]], *b = &g.vertices[g.indices[i+1]],
                                      *c = &g.vertices[g.indices[i+2]];
                u32 s = 0;
                while (s < slats && slat_params[s] != a->param) s++;
                if (s == slats && slats < 8) slat_params[slats++] = a->param;
                if (s >= 8) { topology = false; continue; }
                const float *x=a->pos, *y=b->pos, *z=c->pos;
                slat_volumes[s] += ((double)x[0]*(y[1]*(double)z[2]-y[2]*(double)z[1]) +
                    (double)x[1]*(y[2]*(double)z[0]-y[0]*(double)z[2]) +
                    (double)x[2]*(y[0]*(double)z[1]-y[1]*(double)z[0]))/6;
                if (a->normal[1] > 0.99f && b->normal[1] > 0.99f && c->normal[1] > 0.99f &&
                    fabsf(x[1]-GARDEN_SEAT_Y) < 0.001f && fabsf(y[1]-GARDEN_SEAT_Y) < 0.001f &&
                    fabsf(z[1]-GARDEN_SEAT_Y) < 0.001f) {
                    receiver &= fabsf(x[1]-GARDEN_SEAT_Y) < 1e-6f && fabsf(y[1]-GARDEN_SEAT_Y) < 1e-6f &&
                                fabsf(z[1]-GARDEN_SEAT_Y) < 1e-6f;
                    double ux=y[0]-(double)x[0], uz=y[2]-(double)x[2];
                    double vx=z[0]-(double)x[0], vz=z[2]-(double)x[2];
                    area += fabs(ux*vz-uz*vx)*0.5;
                }
            }
            topology &= slats == 8;
            for (u32 s = 0; s < slats; s++) topology &= slat_volumes[s] > 0;
        }
        if (part->material == GARDEN_MAT_ROCK && rocks < 2) {
            const garden_boulder_t *b = &GARDEN_BOULDERS[rocks];
            rock[rocks++] = part;
            bool closed;
            double volume = props_volume(&g,part,points,edges,ids,&closed);
            topology &= closed && volume > 0;
            double ground = garden_height(b->x,b->z), low = INFINITY, high = -INFINITY;
            for (u32 i = part->first_index; i < part->first_index+part->index_count; i++) {
                const float *p0 = g.vertices[g.indices[i]].pos;
                low = fmin(low,p0[1]);
                high = fmax(high,p0[1]);
            }
            /* A quarter to a third of the stone is in the ground. */
            buried &= (ground-low)/(high-low) >= 0.25 && (ground-low)/(high-low) <= 0.34;
            printf("# boulder %u: %.3f of its height buried\n",rocks,(ground-low)/(high-low));
            tops[rocks-1] = high-ground;
            /* No flat top: of the area in its upper sixth, under a tenth
               faces within 5 degrees of straight up (a cut top is all of it). */
            double top_area = 0, level_area = 0;
            for (u32 i = part->first_index; i < part->first_index+part->index_count; i += 3) {
                const float *a = g.vertices[g.indices[i]].pos, *c = g.vertices[g.indices[i+1]].pos,
                            *d = g.vertices[g.indices[i+2]].pos;
                if (fmin(a[1],fmin(c[1],d[1])) < high-(high-low)/6) continue;
                double ux = c[0]-(double)a[0], uy = c[1]-(double)a[1], uz = c[2]-(double)a[2];
                double vx = d[0]-(double)a[0], vy = d[1]-(double)a[1], vz = d[2]-(double)a[2];
                double nx = uy*vz-uz*vy, ny = uz*vx-ux*vz, nz = ux*vy-uy*vx, twice_face_area = sqrt(nx*nx+ny*ny+nz*nz);
                top_area += twice_face_area;
                level_area += ny > twice_face_area*cos(5*pi/180) ? twice_face_area : 0;
            }
            rounded &= top_area > 0 && level_area < 0.1*top_area;
            /* The table's footprint is the stone's where it meets the ground. */
            double section[16];
            props_rock_section(&g,part,b,ground+0.01,section);
            footprints &= section[0] >= 0.75*b->half[0] && section[8] >= 0.75*b->half[0] &&
                          section[4] >= 0.75*b->half[2] && section[12] >= 0.75*b->half[2];
            double cyaw=cos(b->yaw), syaw=sin(b->yaw);
            double centre_y = (low+high)*0.5;
            for (u32 i = part->first_index; i < part->first_index+part->index_count; i++) {
                u32 vi = g.indices[i];
                const float *p0 = g.vertices[vi].pos;
                double dx=p0[0]-(double)b->x, dz=p0[2]-(double)b->z;
                local[vi] = (fvec3){(f32)((cyaw*dx-syaw*dz)/b->half[0]),
                    (f32)((p0[1]-centre_y)/b->half[1]),(f32)((syaw*dx+cyaw*dz)/b->half[2])};
            }
        }
    }
    double expected_area = 4*(0.095-2*0.006)*1.5;
    TAP_OK(receiver && fabs(area/expected_area-1) < 0.01,
           "seat receiver is exactly level and its flat tops match the specified area");
    TAP_OK(clearance,"wood and iron stay above ground and leave the seat receiver clear");
    TAP_OK(feet,"cast feet, including rounded toe caps, stay within the measured footprint");
    TAP_OK(frame_profile,"13 silhouette rows match side-view measurements within 2 mm");
    TAP_OK(bench_triangles < 40000,"the complete bench stays under 40,000 triangles");
    TAP_OK(iron_faces,"cast curves do not fold triangles against their outward normals");
    TAP_OK(back_bottom >= GARDEN_SEAT_Y && back_bottom-GARDEN_SEAT_Y <= 0.03 &&
           fabs(back_top-0.86) < 0.0001,
           "reclining back leaves at most a 30 mm seat opening and retains its top edge");
    TAP_OK(topology && rocks == 2,"all slats, cast strokes and both boulders are closed and face outward");
    TAP_OK(fabs(wood_volume/expected_wood-1) < 0.02,"eight rounded slats match the closed-form volume");
    TAP_OK(buried && rocks == 2,"a quarter to a third of each boulder's height is below ground");
    printf("# boulder tops %.3f %.3f m above ground\n",tops[0],tops[1]);
    TAP_OK(rocks == 2 && fabs(tops[1]-0.44) < 0.06,"the boulder by the bench stands about seat height, 0.44 m");
    TAP_OK(rounded && rocks == 2,"neither boulder has a flat top");
    TAP_OK(footprints && rocks == 2,"boulders fill their table footprints where they meet the ground");
    double difference = 0;
    bool sampled = rocks == 2;
    if (sampled) for (u32 i = 0; i < 200; i++) {
        double y=1-2*(i+0.5)/200, r=sqrt(1-y*y), angle=i*pi*(3-sqrt(5));
        fvec3 d = {(f32)(r*cos(angle)),(f32)y,(f32)(r*sin(angle))};
        double a=props_radius(&g,rock[0],local,d), b=props_radius(&g,rock[1],local,d);
        sampled &= a > 0 && b > 0;
        difference = fmax(difference,fabs(a-b));
    }
    TAP_OK(sampled && difference > 0.08,"200 mesh ray samples distinguish the normalized boulder shapes");
}

#endif
