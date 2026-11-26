/* Independent double-precision spherical scattering host oracle.
   Second order defaults: 128 view cells, 2048 Fibonacci directions, 64 incoming
   cells, 400 sun cells; sun T: 256x256 (sqrt altitude, cosine), flux: 16384
   sqrt-separation intervals. Midpoint ray cells cluster at both endpoints.
   SKY_REFERENCE_REFINEMENT=2 doubles ALL counts (including table dimensions)
   for the convergence run; SKY_REFERENCE_ZENITH_ONLY=1 saves the other 8 views.
   No atmosphere or integration implementation is shared with the renderer. */
#include "world/sky.h"
#include "world/eclipse.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#ifndef SKY_REFERENCE_REFINEMENT
#define SKY_REFERENCE_REFINEMENT 1
#endif
#ifndef SKY_REFERENCE_ZENITH_ONLY
#define SKY_REFERENCE_ZENITH_ONLY 0
#endif
#define VIEW_STEPS (128 * SKY_REFERENCE_REFINEMENT)
#define INCOMING_STEPS (64 * SKY_REFERENCE_REFINEMENT)
#define DIRECTIONS (2048 * SKY_REFERENCE_REFINEMENT)
#define SUN_STEPS (400 * SKY_REFERENCE_REFINEMENT)
#define SUN_TABLE (256 * SKY_REFERENCE_REFINEMENT)
#define FLUX_TABLE (16384 * SKY_REFERENCE_REFINEMENT)

static const double pi = 3.14159265358979323846;
static const double ground = SKY_GROUND_RADIUS_KM, top = SKY_TOP_RADIUS_KM;
static const double ray_coeff[3] = SKY_RAYLEIGH_SCATTERING_PER_KM;
static const double mie_coeff[3] = SKY_MIE_SCATTERING_PER_KM;
static const double mie_ext[3] = SKY_MIE_EXTINCTION_PER_KM;
static const double ozone[3] = SKY_OZONE_ABSORPTION_PER_KM;
static const double white[3] = SKY_SOLAR_WHITE;
static const double limb_u[3] = ECLIPSE_LIMB_U_RGB, limb_v[3] = ECLIPSE_LIMB_V_RGB;

typedef struct { double x, y, z; } vec;
typedef struct { double ray[3], mie[3], ext[3]; } medium_t;
typedef struct { vec w; double pr, pm; } direction_t;
typedef struct { double air[3], floor[3]; } second_t;
static vec observer, sun, right, up;
static eclipse_state_t state;
static double sun_table[SUN_TABLE + 1][SUN_TABLE + 1][3];
static double flux_table[FLUX_TABLE + 1][3];
static direction_t directions[DIRECTIONS];
static double view_edges[VIEW_STEPS + 1], incoming_edges[INCOMING_STEPS + 1];

static vec add(vec a, vec b) { return (vec){a.x+b.x, a.y+b.y, a.z+b.z}; }
static vec scale(vec a, double s) { return (vec){a.x*s, a.y*s, a.z*s}; }
static double dot(vec a, vec b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static vec normalize(vec a) { return scale(a, 1.0/sqrt(dot(a,a))); }
static double clamp(double a, double lo, double hi) { return fmax(lo, fmin(hi, a)); }
static double altitude(vec p) { return fmax(0.0, sqrt(dot(p,p))-ground); }
static vec direction(double az, double el) {
    az *= pi/180.0; el *= pi/180.0;
    return (vec){cos(el)*sin(az), sin(el), cos(el)*cos(az)};
}

/* Nearest forward boundary; points on the floor looking down exit immediately. */
static double ray_exit(vec p, vec w, bool *floor_hit) {
    double b = dot(p,w), r2 = dot(p,p);
    double disc = b*b - (r2-ground*ground);
    *floor_hit = false;
    if (b < 0 && disc >= 0) {
        double t = -b-sqrt(disc);
        if (t >= -1e-7) {
            *floor_hit = true;
            return fmax(t,0.0);
        }
    }
    return fmax(0.0, -b+sqrt(fmax(0.0, b*b+top*top-r2)));
}
static medium_t medium(double h) {
    double dr = exp(-h/SKY_RAYLEIGH_SCALE_HEIGHT_KM);
    double dm = exp(-h/SKY_MIE_SCALE_HEIGHT_KM);
    double dz = fmax(0.0, 1.0-fabs(h-SKY_OZONE_CENTRE_KM)/SKY_OZONE_HALF_WIDTH_KM);
    medium_t m;
    for (int c=0; c<3; c++) {
        m.ray[c] = ray_coeff[c]*dr;
        m.mie[c] = mie_coeff[c]*dm;
        m.ext[c] = m.ray[c]+mie_ext[c]*dm+ozone[c]*dz;
    }
    return m;
}
static double phase_ray(double c) { return 3.0/(16.0*pi)*(1.0+c*c); }
static double phase_mie(double c) {
    double g=SKY_MIE_PHASE_G, lobe=1.0+g*g-2.0*g*c;
    return 3.0*(1.0-g*g)*(1.0+c*c)/(8.0*pi*(2.0+g*g)*lobe*sqrt(lobe));
}
static void sun_exact(vec p, double out[3]) {
    bool hit;
    double end=ray_exit(p,sun,&hit), tau[3]={0};
    if (hit) {
        for (int c=0; c<3; c++) out[c]=0;
        return;
    }
    double dt=end/SUN_STEPS;
    for (int i=0; i<SUN_STEPS; i++) {
        medium_t m=medium(altitude(add(p,scale(sun,(i+0.5)*dt))));
        for (int c=0; c<3; c++) tau[c]+=m.ext[c]*dt;
    }
    for (int c=0; c<3; c++) out[c]=exp(-tau[c]);
}
static double separation(vec p) {
    vec offset=add(p,scale(observer,-1));
    return hypot(state.moon_x-dot(offset,right)/state.km_per_disc_unit,
                 state.moon_y-dot(offset,up)/state.km_per_disc_unit);
}
static void flux_exact(vec p, double out[3]) {
    double d=separation(p);
    for (int c=0; c<3; c++) out[c]=eclipse_visible_flux(d,state.moon_ratio,(f32)limb_u[c],(f32)limb_v[c]);
}

/* Independent Cartesian photosphere integral near the level horizon. The
   renderer uses radial angular intervals, so this also checks that clipping. */
static void direct_flux_exact(double out[3]) {
    for(int c=0;c<3;c++) out[c]=0;
    if(sun.y<=0 || state.separation<=state.moon_ratio-1.0) return;
    if(sun.y>=ECLIPSE_SUN_TAN_RADIUS) { flux_exact(observer,out); return; }
    const int n=1024;
    for(int j=0;j<n;j++) for(int i=0;i<n;i++) {
        double x=-1+(i+0.5)*2/n,y=-1+(j+0.5)*2/n,r2=x*x+y*y;
        double dx=x-state.moon_x,dy=y-state.moon_y;
        if(r2>1 || dx*dx+dy*dy<=(double)state.moon_ratio*state.moon_ratio ||
           sun.y+ECLIPSE_SUN_TAN_RADIUS*(x*right.y+y*up.y)<=0) continue;
        double mu=sqrt(1-r2);
        for(int c=0;c<3;c++) out[c]+=1-limb_u[c]*(1-mu)-limb_v[c]*r2;
    }
    for(int c=0;c<3;c++) out[c]*=4/(n*n*pi*(1-limb_u[c]/3-limb_v[c]/2));
}

static void single(vec w, double out[3]) {
    const int steps=2000*SKY_REFERENCE_REFINEMENT;
    bool hit;
    double dt=ray_exit(observer,w,&hit)/steps, tau[3]={0};
    double pr=phase_ray(dot(sun,w)), pm=phase_mie(dot(sun,w));
    for (int c=0; c<3; c++) out[c]=0;
    for (int i=0; i<steps; i++) {
        vec p=add(observer,scale(w,(i+0.5)*dt));
        medium_t m=medium(altitude(p));
        double ts[3], flux[3];
        sun_exact(p,ts); flux_exact(p,flux);
        for (int c=0; c<3; c++) {
            out[c]+=exp(-tau[c]-0.5*m.ext[c]*dt)*(m.ray[c]*pr+m.mie[c]*pm)*ts[c]*flux[c]*dt;
            tau[c]+=m.ext[c]*dt;
        }
    }
    for (int c=0; c<3; c++) out[c]*=SKY_SOLAR_ILLUMINANCE_LUX*white[c];
}

static void prepare_tables(void) {
    /* By spherical symmetry T_sun depends only on altitude and solar cosine.
       Rotate each table point to have the required cosine to the fixed sun. */
    for (int i=0; i<=SUN_TABLE; i++) {
        double h=(top-ground)*(double)i*i/((double)SUN_TABLE*SUN_TABLE);
        for (int j=0; j<=SUN_TABLE; j++) {
            double mu=-1.0+2.0*j/SUN_TABLE;
            vec normal=add(scale(sun,mu),scale(right,sqrt(fmax(0.0,1.0-mu*mu))));
            sun_exact(scale(normal,ground+h),sun_table[i][j]);
        }
    }
    for (int i=0; i<=FLUX_TABLE; i++) {
        double u=(double)i/FLUX_TABLE;
        f32 d=(f32)((state.moon_ratio-1.0)+2.0*u*u);
        for (int c=0; c<3; c++)
            flux_table[i][c]=eclipse_visible_flux(d,state.moon_ratio,(f32)limb_u[c],(f32)limb_v[c]);
    }
    const double golden=pi*(3.0-sqrt(5.0));
    for (int i=0; i<DIRECTIONS; i++) {
        double y=1.0-2.0*(i+0.5)/DIRECTIONS, r=sqrt(1.0-y*y), a=golden*i;
        vec w={r*cos(a),y,r*sin(a)};
        directions[i]=(direction_t){w,phase_ray(dot(sun,w)),phase_mie(dot(sun,w))};
    }
    for (int i=0; i<=VIEW_STEPS; i++) {
        double sn=sin(0.5*pi*i/VIEW_STEPS);
        view_edges[i]=sn*sn;
    }
    for (int i=0; i<=INCOMING_STEPS; i++) {
        double sn=sin(0.5*pi*i/INCOMING_STEPS);
        incoming_edges[i]=sn*sn;
    }
}
static void sun_lookup(vec p, double h, double out[3]) {
    bool hit;
    (void)ray_exit(p,sun,&hit);
    if (hit) {
        for (int c=0; c<3; c++) out[c]=0;
        return;
    }
    double a=clamp(sqrt(h/(top-ground))*SUN_TABLE,0,SUN_TABLE);
    double b=clamp((dot(p,sun)/(ground+h)+1.0)*0.5*SUN_TABLE,0,SUN_TABLE);
    int i=(int)fmin(a,SUN_TABLE-1), j=(int)fmin(b,SUN_TABLE-1);
    a-=i; b-=j;
    for (int c=0; c<3; c++) {
        double lo=sun_table[i][j][c]*(1-b)+sun_table[i][j+1][c]*b;
        double hi=sun_table[i+1][j][c]*(1-b)+sun_table[i+1][j+1][c]*b;
        out[c]=lo*(1-a)+hi*a;
    }
}
static void flux_lookup(vec p, double out[3]) {
    double d=separation(p);
    double index=clamp(sqrt(fmax(0.0,d-(state.moon_ratio-1.0))/2.0),0,1)*FLUX_TABLE;
    int i=(int)fmin(index,FLUX_TABLE-1);
    double f=index-i;
    for (int c=0; c<3; c++) out[c]=flux_table[i][c]*(1-f)+flux_table[i+1][c]*f;
}

/* Lin and attenuated Lambert floor, without the common E0 until final output. */
static second_t incoming(vec x, const direction_t *dir) {
    second_t out={0};
    bool hit;
    double end=ray_exit(x,dir->w,&hit), tau[3]={0};
    for (int i=0; i<INCOMING_STEPS; i++) {
        double t0=end*incoming_edges[i], t1=end*incoming_edges[i+1], dt=t1-t0;
        vec q=add(x,scale(dir->w,0.5*(t0+t1)));
        double h=altitude(q), ts[3], flux[3];
        medium_t m=medium(h);
        sun_lookup(q,h,ts); flux_lookup(q,flux);
        for (int c=0; c<3; c++) {
            out.air[c]+=exp(-tau[c]-0.5*m.ext[c]*dt)*
                (m.ray[c]*dir->pr+m.mie[c]*dir->pm)*ts[c]*flux[c]*dt;
            tau[c]+=m.ext[c]*dt;
        }
    }
    if (hit) {
        vec g=add(x,scale(dir->w,end));
        double ts[3], flux[3], cosine=fmax(0.0,dot(normalize(g),sun));
        sun_lookup(g,0,ts); flux_lookup(g,flux);
        for (int c=0; c<3; c++)
            out.floor[c]=exp(-tau[c])*SKY_FLOOR_ALBEDO/pi*ts[c]*cosine*flux[c];
    }
    return out;
}
static second_t second(vec w) {
    second_t out={0};
    bool hit;
    double end=ray_exit(observer,w,&hit), tau[3]={0};
    for (int i=0; i<VIEW_STEPS; i++) {
        double t0=end*view_edges[i], t1=end*view_edges[i+1], dt=t1-t0;
        vec x=add(observer,scale(w,0.5*(t0+t1)));
        medium_t m=medium(altitude(x));
        double air[3]={0}, floor_light[3]={0};
        for (int j=0; j<DIRECTIONS; j++) {
            second_t lin=incoming(x,&directions[j]);
            double cosine=dot(w,directions[j].w);
            double pr=phase_ray(cosine), pm=phase_mie(cosine);
            for (int c=0; c<3; c++) {
                double scatter=(4.0*pi/DIRECTIONS)*(m.ray[c]*pr+m.mie[c]*pm);
                air[c]+=scatter*lin.air[c];
                floor_light[c]+=scatter*lin.floor[c];
            }
        }
        for (int c=0; c<3; c++) {
            double measure=exp(-tau[c]-0.5*m.ext[c]*dt)*dt;
            out.air[c]+=measure*air[c];
            out.floor[c]+=measure*floor_light[c];
            tau[c]+=m.ext[c]*dt;
        }
    }
    for (int c=0; c<3; c++) {
        out.air[c]*=SKY_SOLAR_ILLUMINANCE_LUX*white[c];
        out.floor[c]*=SKY_SOLAR_ILLUMINANCE_LUX*white[c];
    }
    return out;
}
static void print_rgb(const double rgb[3]) { printf("[%.6g,%.6g,%.6g]",rgb[0],rgb[1],rgb[2]); }

/* Backwards path tracing with next-event estimation at each air collision
   and Lambert reflection. Null collisions sample the inhomogeneous free
   path. The only lookups are the oracle's direct solar T and disc integral. */
static uint64_t random_state = UINT64_C(0x9e3779b97f4a7c15);
static double uniform(void) {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return ((random_state >> 12) + 0.5) * 0x1p-52;
}
static vec cross_product(vec a, vec b) {
    return (vec){a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}
static vec scatter_direction(vec axis, double cosine) {
    vec helper = fabs(axis.x) < 0.9 ? (vec){1,0,0} : (vec){0,1,0};
    vec u = normalize(cross_product(axis,helper)), v = cross_product(axis,u);
    double phi = 2*pi*uniform(), sine = sqrt(fmax(0,1-cosine*cosine));
    return add(scale(axis,cosine),add(scale(u,sine*cos(phi)),scale(v,sine*sin(phi))));
}
static double trace_path(vec w, int c, long max_order) {
    vec p = observer;
    double weight = 1, light = 0;
    double majorant = mie_ext[c]+ray_coeff[c]+ozone[c];
    for (long order=1; order<=max_order; order++) {
        bool floor_hit;
        double end = ray_exit(p,w,&floor_hit), t = 0;
        medium_t m;
        for (;;) {
            t -= log(uniform())/majorant;
            if (t >= end) break;
            vec q = add(p,scale(w,t));
            m = medium(altitude(q));
            if (uniform()*majorant < m.ext[c]) { p=q; break; }
        }
        double kernel, cosine, continuation = 1;
        vec axis = w;
        if (t >= end) {
            if (!floor_hit) break;
            p = add(p,scale(w,end));
            axis = normalize(p);
            p = add(p,scale(axis,1e-6));
            weight *= SKY_FLOOR_ALBEDO;
            kernel = fmax(0,dot(axis,sun))/pi;
            cosine = sqrt(uniform());
        } else {
            double scattering = m.ray[c]+m.mie[c], cs=dot(w,sun);
            weight *= scattering/m.ext[c];
            kernel = (m.ray[c]*phase_ray(cs)+m.mie[c]*phase_mie(cs))/scattering;
            if (uniform()*scattering < m.ray[c]) {
                do { cosine=2*uniform()-1; } while (2*uniform()>1+cosine*cosine);
            } else {
                /* Sample Henyey-Greenstein, importance weight the outgoing
                   path by Cornette-Shanks / HG after scoring this vertex. */
                double g=SKY_MIE_PHASE_G;
                double u=(1-g*g)/(1-g+2*g*uniform());
                cosine=(1+g*g-u*u)/(2*g);
                continuation=3*(1+cosine*cosine)/(2*(2+g*g));
            }
        }
        double trans[3], flux[3];
        sun_lookup(p,altitude(p),trans);
        flux_lookup(p,flux);
        light += weight*kernel*trans[c]*flux[c];
        weight *= continuation;
        w = scatter_direction(axis,cosine);
        if (order>=5) {
            double survival=fmin(0.95,weight);
            if (uniform()>=survival) break;
            weight/=survival;
        }
    }
    return light;
}
static double luminance(const double rgb[3]) {
    return 0.2126*rgb[0]+0.7152*rgb[1]+0.0722*rgb[2];
}

static double luminance_error(const double se[3]) {
    return hypot(hypot(0.2126*se[0],0.7152*se[1]),0.0722*se[2]);
}

static void all_orders(double path, double travel, long n, long max_order) {
    prepare_tables();
    double az_s=atan2(sun.x,sun.z)*180/pi;
    double ts[3], disc[3], direct[3], corona=0;
    sun_exact(observer,ts);
    direct_flux_exact(disc);
    for (int c=0;c<3;c++) {
        double beam=SKY_SOLAR_ILLUMINANCE_LUX*white[c]*ts[c]*fmax(0,sun.y);
        direct[c]=beam*disc[c];
        corona+=beam*sky_corona_beam_share(state.moon_ratio)/3;
    }
    printf("{\"path\":%.9g,\"travel\":%.9g,\"paths\":%ld,",path,travel,n);
    if (max_order!=LONG_MAX) printf("\"max_order\":%ld,",max_order);
    printf("\"sun_y\":%.9g,\"corona_horizontal_lux\":%.9g,\"direct_horizontal_lux\":",sun.y,corona);
    print_rgb(direct);
    printf(",\"samples\":[");
    enum { VIEWS = 15 }; /* zenith, sunward/antisolar at 30, twelve bearings at 5 */
    double zenith=0, zenith_se=0, side=0, side_se=0, ratio=NAN, ratio_error=NAN;
    for (int i=0;i<=VIEWS;i++) {
        int el=i==0?90:i<=2?30:5;
        double az=az_s-(i==2?180:i>=3?(i-3)*30:0);
        vec view=direction(az,el);
        double rgb[3],stderr_rgb[3];
        for (int c=0;c<3;c++) {
            double sum=0,squares=0;
            for (long j=0;j<n;j++) {
                vec w=i==VIEWS?scatter_direction((vec){0,1,0},sqrt(uniform())):view;
                double value=trace_path(w,c,max_order);
                sum+=value;
                squares+=value*value;
            }
            double factor=SKY_SOLAR_ILLUMINANCE_LUX*white[c]*(i==VIEWS?pi:1);
            rgb[c]=factor*sum/n;
            stderr_rgb[c]=factor*sqrt(fmax(0,(squares-sum*sum/n)/(n-1)/n));
        }
        if (i==0) {
            zenith=luminance(rgb);
            zenith_se=luminance_error(stderr_rgb);
            if (rgb[1]>0) {
                ratio=rgb[2]/rgb[1];
                ratio_error=hypot(stderr_rgb[2],ratio*stderr_rgb[1])/rgb[1];
            }
        } else if (i==6) { /* 5 degrees high, clockwise 90 degrees from the Sun */
            side=luminance(rgb);
            side_se=luminance_error(stderr_rgb);
        }
        if (i==VIEWS) printf("],\"e_up_lux\":{");
        else printf("%s{\"az\":%.9g,\"el\":%d,",i?",":"",az,el);
        printf("\"rgb\":"); print_rgb(rgb);
        printf(",\"stderr\":"); print_rgb(stderr_rgb); printf("}");
        if (i==VIEWS) {
            /* Independent channel streams. Beam and mean corona are deterministic. */
            printf(",\"summary\":{\"sky_lux\":%.9g,\"ground_lux\":%.9g,\"lux_stderr\":%.6g,"
                   "\"zenith_cd_m2\":%.7g,\"zenith_stderr\":%.6g,\"side_cd_m2\":%.7g,\"side_stderr\":%.6g,",
                   luminance(rgb),luminance(rgb)+luminance(direct)+corona,luminance_error(stderr_rgb),
                   zenith,zenith_se,side,side_se);
            if (isfinite(ratio))
                printf("\"zenith_blue_green\":%.7g,\"ratio_stderr\":%.6g}",ratio,ratio_error);
            else
                printf("\"zenith_blue_green\":null,\"ratio_stderr\":null}");
        }
    }
    puts("}");
}
static bool positive_long(const char *s, long *value) {
    char *end;
    errno=0;
    *value=strtol(s,&end,10);
    return !errno && end!=s && !*end && *value>0;
}

/* Offline fragment passes in sky_tables.cpp. The transport oracle above is independent. */
void sky_ground_table(void);
void sky_page(const eclipse_state_t *state);

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "ground")) {
        sky_ground_table();
        return 0;
    }
    bool page = argc >= 2 && !strcmp(argv[1], "page");
    bool all = argc>=2 && !strcmp(argv[1],"all");
    if (argc<3 || argc>(all?6:4) || (!all && !page && strcmp(argv[1],"single") && strcmp(argv[1],"second"))) {
        fprintf(stderr,"usage: sky_reference {single|second} <slider> [path]\n       sky_reference ground\n       sky_reference page <travel> [path]\n       sky_reference all <page travel> [path [paths per channel [max order]]]\n");
        return 1;
    }
    char *tail;
    errno=0;
    double position=strtod(argv[2],&tail);
    if (errno || tail==argv[2] || *tail || !isfinite(position) || position<0 || position>1) {
        fprintf(stderr,"position must be a finite number in [0,1]\n");
        return 1;
    }
    double path=eclipse_reference_path();
    if(argc>=4) {
        errno=0; path=strtod(argv[3],&tail);
        if(errno || tail==argv[3] || *tail || !isfinite(path) || path<0 || path>1) {
            fprintf(stderr,"path must be a finite number in [0,1]\n"); return 1;
        }
    }
    eclipse_place_t place=eclipse_place_from_path((f32)path);
    observer=(vec){0,ground+SKY_OBSERVER_ALTITUDE_KM,0};
    state=(all || page) ? eclipse_state_for_place((f32)position,&place) : eclipse_state_from_slider_at_place((f32)position,&place);
    sun=(vec){state.sun_dir.x,state.sun_dir.y,state.sun_dir.z};
    right=(vec){state.sun_right.x,state.sun_right.y,state.sun_right.z};
    up=(vec){state.sun_up.x,state.sun_up.y,state.sun_up.z};
    if (page) { sky_page(&state); return 0; }
    if (all) {
        long n=4000000, orders=LONG_MAX;
        if ((argc>=5 && (!positive_long(argv[4],&n) || n<2)) || (argc>=6 && !positive_long(argv[5],&orders))) {
            fprintf(stderr,"expected at least two paths and a positive order limit\n"); return 1;
        }
        all_orders(path,position,n,orders);
        return 0;
    }
    if (!strcmp(argv[1],"single")) {
        double ts[3], flux[3], direct[3], direct_flux[3];
        sun_exact(observer,ts); flux_exact(observer,flux); direct_flux_exact(direct_flux);
        for (int c=0; c<3; c++) direct[c]=SKY_SOLAR_ILLUMINANCE_LUX*white[c]*ts[c]*direct_flux[c];
        printf("{\"path\":%.9g,\"slider\":%.6g,\"separation\":%.6g,\"flux_rgb\":",path,position,(double)state.separation);
        print_rgb(flux); printf(",\"sun_transmittance\":"); print_rgb(ts);
        printf(",\"e_sun_lux\":"); print_rgb(direct); printf(",\"samples\":[");
        const int elevations[]={2,5,10,20,30,45,60,75};
        for (int i=0; i<97; i++) {
            int az=i==96?0:(i/8)*30, el=i==96?90:elevations[i%8];
            double rgb[3]; single(direction(az,el),rgb);
            printf("%s{\"az\":%d,\"el\":%d,\"rgb\":",i?",":"",az,el);
            print_rgb(rgb); printf("}");
        }
    } else {
        prepare_tables();
        fprintf(stderr,"second: view=%d, sphere=%d, incoming=%d, sun=%d, T=%dx%d intervals, flux=%d intervals\n",
                VIEW_STEPS,DIRECTIONS,INCOMING_STEPS,SUN_STEPS,SUN_TABLE,SUN_TABLE,FLUX_TABLE);
        printf("{\"path\":%.9g,\"slider\":%.6g,\"samples\":[",path,position);
        int count=SKY_REFERENCE_ZENITH_ONLY?1:9;
        for (int i=0; i<count; i++) {
            int az=i==0?0:((i-1)%4)*90, el=i==0?90:(i<=4?45:10);
            second_t light=second(direction(az,el));
            printf("%s{\"az\":%d,\"el\":%d,\"air_rgb\":",i?",":"",az,el);
            print_rgb(light.air); printf(",\"floor_rgb\":"); print_rgb(light.floor); printf("}");
        }
    }
    printf("]}\n");
    return 0;
}
