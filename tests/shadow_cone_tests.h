/* Independent oracle: sample directions, intersect each ray with the
   caster-minus-receiver box by slabs. A sampled direction's exact box
   intersection includes every hit from projecting any grid of box points. */
static f32 cone_random(u32 *seed) {
    *seed = *seed * 1664525u + 1013904223u;
    return (*seed >> 8) / 16777216.0f;
}

static void test_shadow_cone(void) {
    tap_begin("current sun cone against brute-force shadows");
    enum { CASES = 2048, RINGS = 8, AZIMUTHS = 64 };
    double cos_phi[AZIMUTHS], sin_phi[AZIMUTHS];
    for (int k = 0; k < AZIMUTHS; k++) {
        double phi = 6.283185307179586*k/AZIMUTHS;
        cos_phi[k] = cos(phi); sin_phi[k] = sin(phi);
    }
    u32 seed = 82319, hits = 0, positives = 0, false_negatives = 0, false_positives = 0;
    for (int n = 0; n < CASES; n++) {
        double az = 6.283185307179586 * cone_random(&seed);
        double sy = n % 8 == 0 ? 1e-6 : cone_random(&seed), sr = sqrt(1 - sy*sy);
        fvec3 sun = { (f32)(sr*cos(az)), (f32)sy, (f32)(sr*sin(az)) };
        double axis[3] = { sun.x, sun.y, sun.z };
        double length = sqrt(axis[0]*axis[0] + axis[1]*axis[1] + axis[2]*axis[2]);
        for (int c = 0; c < 3; c++) axis[c] /= length;
        double right[3] = { -sin(az), 0, cos(az) };
        double up[3] = { axis[1]*right[2], axis[2]*right[0]-axis[0]*right[2], -axis[1]*right[0] };
        f32 cone = n % 4 == 0 ? 0 : n % 4 == 1 ? ECLIPSE_SUN_TAN_RADIUS + 1e-5f :
                   n % 4 == 2 ? 0.03f : 0.15f;
        f32 rlo[3], rhi[3], lo[3], hi[3];
        double distance = 0.01 + 8 * cone_random(&seed);
        for (int c = 0; c < 3; c++) {
            rlo[c] = -2 + 4 * cone_random(&seed);
            rhi[c] = rlo[c] + (c == 1 ? 0 : 0.02f + cone_random(&seed));
            f32 half = 0.002f + 0.4f * cone_random(&seed);
            f32 centre = (rlo[c]+rhi[c])*0.5f + (f32)(axis[c]*distance) +
                         (cone_random(&seed)-0.5f) * (c == 1 ? 0.5f : 2.5f);
            lo[c] = centre-half; hi[c] = centre+half;
        }
        shadow_cone_t query = shadow_cone(sun, cone);
        bool actual = shadow_cone_reaches(&query, lo, hi, rlo, rhi), brute = false;
        for (int ring = 0; ring <= (cone == 0 ? 0 : RINGS) && !brute; ring++) {
            double a = cone * ring / RINGS, ca = cos(a), sa = sin(a);
            for (int k = 0; k < (ring ? AZIMUTHS : 1) && !brute; k++) {
                double d[3];
                for (int c = 0; c < 3; c++)
                    d[c] = ca*axis[c] + sa*(cos_phi[k]*right[c] + sin_phi[k]*up[c]);
                if (d[1] <= 0 || hi[1] < rlo[1]) continue;
                double near = 0, far = 1e30;
                for (int c = 0; c < 3; c++) {
                    double l = c == 1 ? fmax(0, (double)lo[c]-rhi[c]) : (double)lo[c]-rhi[c];
                    double h = (double)hi[c]-rlo[c];
                    if (fabs(d[c]) < 1e-15) {
                        if (l > 0 || h < 0) far = -1;
                    } else {
                        double t0 = l/d[c], t1 = h/d[c];
                        near = fmax(near, fmin(t0,t1)); far = fmin(far, fmax(t0,t1));
                    }
                }
                if (near > far) continue;
                brute = true;
            }
        }
        hits += brute; positives += actual;
        false_negatives += brute && !actual; false_positives += actual && !brute;
    }
    printf("# cone: %d boxes, up to %d directions/box; hits=%u selected=%u FN=%u FP=%u (%.3f%% of selected)\n",
           CASES, 1+RINGS*AZIMUTHS, hits, positives, false_negatives, false_positives,
           100.0*false_positives/positives);
    TAP_OK(hits > 100 && false_negatives == 0,
           "no exact sampled-direction box intersection is culled");
    TAP_OK(false_positives * 100 <= positives,
           "at most 1% of the boxes kept have no sampled-direction intersection: the cone does reject");
}
