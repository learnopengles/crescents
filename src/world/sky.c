#include "world/sky.h"
#include <math.h>

/* One immutable catalogue, no runtime file access. Positions are degrees in
   the apparent equator/equinox of 2024-04-08 18:00 UT; magnitudes are airless V.

   Planets: JPL Horizons DE441.
   https://ssd.jpl.nasa.gov/api/horizons.api
   COMMAND=299,499,599,699; CENTER=500@399; QUANTITIES=2,9; ANG_FORMAT=DEG.
   Mercury (199) is V=+4.793 and excluded. Motion over the path is neglected.
   Planet colour approximation from the measured B-V in Table 1, Neuhaeuser &
   Neuhaeuser 2023: https://academic.oup.com/astrogeo/article/64/1/1.38/6988379

   Stars: all 48 entries with Vmag < 2.0, Yale Bright Star Catalogue 5th revised
   edition (Hoffleit & Warren 1991), VizieR V/50/catalog:
   https://vizier.cds.unistra.fr/local/viz-bin/VizieR-3?-source=V%2F50%2Fcatalog
   Query columns HR,Name,RAJ2000,DEJ2000,pmRA,pmDE,Vmag,B-V, Vmag=<2.0.
   Applied FK5 proper motion for 24.2690 years (pmRA = cos(dec)*dRA/dt), then
   IAU 1976 precession (Meeus AA ch.21), four-term nutation (ch.22) and annual
   aberration (20.49552 arcsec, Earth's orbital velocity tangent to the Sun's
   ecliptic longitude). This puts stars in the apparent frame, not J2000.
   Approximation errors are arcseconds, below the catalogue/point-source scale.

   Colour: Ballesteros 2012 eq.14, T = 4600 (1/(0.92 B-V+1.7) +
   1/(0.92 B-V+0.62)), https://arxiv.org/abs/1201.1809 ; integrate Planck's
   spectrum at 1 nm, 360..830 nm, with Wyman/Sloan/Shirley 2013 eq.4 CIE1931
   fits, https://jcgt.org/published/0002/02/01/ ; XYZ -> linear sRGB, normalise
   by Rec.709 luminance. Blackbody colours approximate stellar spectra.
   Each row: RA, Dec, V magnitude, linear sRGB of unit luminance. */
const sky_source_t sky_catalogue[SKY_SOURCE_COUNT] = {
    { 4.656893971f,  0.385772304f, -3.876f, { 1.1712022f, 0.9680362f, 0.8125062f } }, /* Venus */
    { 344.849565035f, -7.812510729f,  1.111f, { 1.4291688f, 0.9221151f, 0.5077839f } }, /* Mars */
    { 46.816903360f,  16.709932796f, -2.043f, { 1.1954582f, 0.9643623f, 0.7774750f } }, /* Jupiter */
    { 346.336482289f, -7.673709030f,  1.066f, { 1.2858444f, 0.9493630f, 0.6599042f } }, /* Saturn */
    { 24.646849146f, -57.114903506f,  0.460f, { 0.8150119f, 0.9940948f, 1.6032119f } }, /* HR 472 Alp Eri */
    { 51.506361463f,  49.947755362f,  1.790f, { 1.0415133f, 0.9845418f, 1.0308864f } }, /* HR 1017 33Alp Per */
    { 69.323408371f,  16.557254902f,  0.850f, { 1.4762845f, 0.9124050f, 0.4652331f } }, /* HR 1457 87Alp Tau */
    { 79.615332189f,  46.024251537f,  0.080f, { 1.1671777f, 0.9686299f, 0.8184758f } }, /* HR 1708 13Alp Aur */
    { 78.922423291f, -8.175706318f,  0.120f, { 0.8576838f, 0.9949483f, 1.4691051f } }, /* HR 1713 19Bet Ori */
    { 81.604618398f,  6.370589645f,  1.640f, { 0.7959755f, 0.9931753f, 1.6683739f } }, /* HR 1790 24Gam Ori */
    { 81.952185282f,  28.628491487f,  1.650f, { 0.8246881f, 0.9944290f, 1.5714085f } }, /* HR 1791 112Bet Tau */
    { 84.357772576f, -1.188033862f,  1.700f, { 0.8054407f, 0.9936770f, 1.6355331f } }, /* HR 1903 46Eps Ori */
    { 89.118177946f,  7.410560022f,  0.500f, { 1.6105465f, 0.8830959f, 0.3602159f } }, /* HR 2061 58Alp Ori */
    { 90.322774783f,  44.951826117f,  1.900f, { 0.8780115f, 0.9948295f, 1.4104257f } }, /* HR 2088 34Bet Aur */
    { 95.939630104f, -17.970471222f,  1.980f, { 0.7928442f, 0.9929894f, 1.6794365f } }, /* HR 2294 2Bet CMa */
    { 96.119542723f, -52.712655699f, -0.720f, { 0.9197937f, 0.9936581f, 1.2989977f } }, /* HR 2326 Alp Car */
    { 99.775860309f,  16.378410170f,  1.930f, { 0.8677991f, 0.9949286f, 1.4395147f } }, /* HR 2421 24Gam Gem */
    { 101.552064881f, -16.751869669f, -1.460f, { 0.8677991f, 0.9949286f, 1.4395147f } }, /* HR 2491 9Alp CMa */
    { 104.892791130f, -29.008413498f,  1.500f, { 0.7991187f, 0.9933519f, 1.6573691f } }, /* HR 2618 21Eps CMa */
    { 107.342904001f, -26.434912190f,  1.840f, { 1.1193137f, 0.9753198f, 0.8931470f } }, /* HR 2693 25Del CMa */
    { 114.035677539f,  31.836633675f,  1.980f, { 0.8780115f, 0.9948295f, 1.4104257f } }, /* HR 2891 66Alp Gem */
    { 115.141752863f,  5.161989530f,  0.380f, { 1.0187170f, 0.9867958f, 1.0756846f } }, /* HR 2943 10Alp CMi */
    { 116.698741825f,  27.968651047f,  1.140f, { 1.2486106f, 0.9557761f, 0.7060158f } }, /* HR 2990 78Bet Gem */
    { 122.569639001f, -47.411920249f,  1.780f, { 0.7959755f, 0.9931753f, 1.6683739f } }, /* HR 3207 Gam2Vel */
    { 125.751818370f, -59.591480772f,  1.860f, { 1.3654674f, 0.9346850f, 0.5708433f } }, /* HR 3307 Eps Car */
    { 131.343348863f, -54.800894122f,  1.960f, { 0.8814368f, 0.9947789f, 1.4008401f } }, /* HR 3485 Del Vel */
    { 138.365572382f, -69.820387137f,  1.680f, { 0.8677991f, 0.9949286f, 1.4395147f } }, /* HR 3685 Bet Car */
    { 142.195930392f, -8.765660852f,  1.980f, { 1.4334388f, 0.9212489f, 0.5037909f } }, /* HR 3748 30Alp Hya */
    { 152.418048464f,  11.848140049f,  1.350f, { 0.8311967f, 0.9946057f, 1.5504928f } }, /* HR 3982 32Alp Leo */
    { 166.313677119f,  61.622039342f,  1.790f, { 1.2775415f, 0.9508196f, 0.6699235f } }, /* HR 4301 50Alp UMa */
    { 186.996475400f, -63.235225059f,  1.330f, { 0.7897248f, 0.9927940f, 1.6905571f } }, /* HR 4730 Alp1Cru */
    { 186.999017409f, -63.235468328f,  1.730f, { 0.7835217f, 0.9923751f, 1.7129723f } }, /* HR 4731 Alp2Cru */
    { 188.135528581f, -57.250825219f,  1.630f, { 1.4978009f, 0.9078640f, 0.4468582f } }, /* HR 4763 Gam Cru */
    { 192.293356327f, -59.822540532f,  1.250f, { 0.7928442f, 0.9929894f, 1.6794365f } }, /* HR 4853 Bet Cru */
    { 193.784205588f,  55.827693214f,  1.770f, { 0.8610447f, 0.9949506f, 1.4591857f } }, /* HR 4905 77Eps UMa */
    { 201.622301092f, -11.289805093f,  0.980f, { 0.7928442f, 0.9929894f, 1.6794365f } }, /* HR 5056 67Alp Vir */
    { 207.133135399f,  49.190405308f,  1.860f, { 0.8054407f, 0.9936770f, 1.6355331f } }, /* HR 5191 85Eta UMa */
    { 211.394323725f, -60.489848147f,  0.610f, { 0.7928442f, 0.9929894f, 1.6794365f } }, /* HR 5267 Bet Cen */
    { 214.197276257f,  19.053710044f, -0.040f, { 1.3443904f, 0.9386892f, 0.5932424f } }, /* HR 5340 16Alp Boo */
    { 220.320973805f, -60.934672397f, -0.010f, { 1.1312027f, 0.9737243f, 0.8739433f } }, /* HR 5459 Alp1Cen */
    { 220.321755646f, -60.934942209f,  1.330f, { 1.1995184f, 0.9637317f, 0.7717655f } }, /* HR 5460 Alp2Cen */
    { 247.726590037f, -26.486070516f,  0.960f, { 1.6018282f, 0.8850651f, 0.3663822f } }, /* HR 6134 21Alp Sco */
    { 252.818247572f, -69.067845004f,  1.920f, { 1.4334388f, 0.9212489f, 0.5037909f } }, /* HR 6217 Alp TrA */
    { 263.815611449f, -37.120507658f,  1.630f, { 0.7959755f, 0.9931753f, 1.6683739f } }, /* HR 6527 35Lam Sco */
    { 264.767576699f, -43.011486462f,  1.870f, { 1.0111790f, 0.9874912f, 1.0909919f } }, /* HR 6553 The Sco */
    { 276.445476978f, -34.372384774f,  1.850f, { 0.8576838f, 0.9949483f, 1.4691051f } }, /* HR 6879 20Eps Sgr */
    { 279.440223596f,  38.799902657f,  0.030f, { 0.8677991f, 0.9949286f, 1.4395147f } }, /* HR 7001 3Alp Lyr */
    { 297.989615451f,  8.928551702f,  0.770f, { 0.9448204f, 0.9924217f, 1.2375508f } }, /* HR 7557 53Alp Aql */
    { 306.885752368f, -56.654314843f,  1.940f, { 0.8022738f, 0.9935192f, 1.6464222f } }, /* HR 7790 Alp Pav */
    { 310.559797913f,  45.360572523f,  1.250f, { 0.8987199f, 0.9943966f, 1.3537353f } }, /* HR 7924 50Alp Cyg */
    { 332.433474819f, -46.842864173f,  1.740f, { 0.8246881f, 0.9944290f, 1.5714085f } }, /* HR 8425 Alp Gru */
    { 344.741890769f, -29.494668800f,  1.160f, { 0.8987199f, 0.9943966f, 1.3537353f } }, /* HR 8728 24Alp PsA */
};

/* Integral of 2r times Baumbach's mean profile from k to 12 solar radii.
   The tail correction is T(3) minus the integral of 2r B(r) (1-smoothstep)
   from 3 to 12, with T(r) the three power terms below and B from scene.glsl.
   Each brightness term a*r^-n contributes 2a/(n-2) times k^(2-n).
   The host sky sampler reports the tail correction (docs/checks.md).
   1.256e-6 converts disc-centre millionths to mean-disc beam units. */
f32 sky_corona_beam_share(f32 k) {
    const double a[3] = SKY_CORONA_COEFFICIENTS;
    return (f32)(1.256e-6 * (4 * a[0] / sqrt(k) + (2 * a[1] / 5) * pow(k, -5) +
                              (2 * a[2] / 15) * pow(k, -15) - 0.08017824));
}

f32 sky_source_illuminance(f32 magnitude) {
    return powf(10.0f, -0.4f * (magnitude + SKY_MAGNITUDE_LUX_ZERO));
}

/* Reduction of the rendered frame at central-line places, including the
   local lunar radius and the coronal fill. Clear RGB includes the Rec.709
   weights. The residual after the local flux is smooth in shadow radius:
   interpolate centre, contact mean, and its gradient along disc up.
   Fit to ingress and egress separately through the tilt term; twilight
   clear light interpolates logarithmically where it changes fastest. */
typedef struct {
    f32 mu, clear[3], centre, edge, tilt, outer_tilt;
} ground_light_row_t;
static const ground_light_row_t ground_light[] = {
/* Ground light inputs 7d68c54dca5a52e9e464227ae367bfb2b30e1cc0afcc4578ceb73ed0d861526b. Generated by make -C tests ground-light. */
    { -0.31000f, { 1.2672e-05f, 0.00012789f, 3.8731e-05f }, 6.4552e-06f, 6.4552e-06f, -2.3410e-06f, -1.1705e-06f },
    { -0.22000f, { 0.0014826f, 0.0098474f, 0.0030425f }, 0.00095782f, 0.0010804f, -0.00011528f, -0.00011528f },
    { -0.20000f, { 0.0034341f, 0.021784f, 0.0063820f }, 0.0018045f, 0.0020197f, -0.00023509f, -0.00024433f },
    { -0.19000f, { 0.0048787f, 0.029926f, 0.0083616f }, 0.0022905f, 0.0025537f, -0.00029671f, -0.00035002f },
    { -0.18000f, { 0.0072484f, 0.042672f, 0.011155f }, 0.0029598f, 0.0033061f, -0.00043373f, -0.00053226f },
    { -0.17000f, { 0.014737f, 0.092676f, 0.025804f }, 0.0054701f, 0.0061777f, -0.00082100f, -0.0010158f },
    { -0.16000f, { 0.028106f, 0.18041f, 0.050884f }, 0.0093494f, 0.010648f, -0.0014790f, -0.0018502f },
    { -0.15000f, { 0.047925f, 0.29977f, 0.081180f }, 0.013539f, 0.015556f, -0.0024245f, -0.0031321f },
    { -0.14000f, { 0.081050f, 0.48359f, 0.12208f }, 0.018276f, 0.021338f, -0.0039174f, -0.0052628f },
    { -0.13000f, { 0.14345f, 0.81166f, 0.18797f }, 0.024433f, 0.029401f, -0.0065434f, -0.0091266f },
    { -0.12000f, { 0.30676f, 1.7543f, 0.42608f }, 0.044297f, 0.054678f, -0.012297f, -0.017630f },
    { -0.10000f, { 1.1678f, 6.3514f, 1.4663f }, 0.097173f, 0.13082f, -0.035988f, -0.056420f },
    { -0.080000f, { 4.2691f, 21.117f, 4.3869f }, 0.17858f, 0.27090f, -0.090802f, -0.16080f },
    { -0.060000f, { 14.819f, 66.570f, 12.603f }, 0.32247f, 0.54325f, -0.20041f, -0.40470f },
    { -0.040000f, { 40.745f, 174.87f, 29.437f }, 0.49509f, 0.91705f, -0.36188f, -0.83097f },
    { -0.030000f, { 61.507f, 263.14f, 42.234f }, 0.59525f, 1.1413f, -0.45572f, -1.1057f },
    { -0.020000f, { 88.289f, 377.51f, 58.204f }, 0.70050f, 1.3807f, -0.55262f, -1.4068f },
    { -0.012000f, { 115.02f, 489.95f, 73.681f }, 0.79485f, 1.5890f, -0.63087f, -1.6606f },
    { 0.0000f, { 165.68f, 694.25f, 101.11f }, 0.94000f, 1.9094f, -0.74520f, -2.0482f },
    { 0.025000f, { 348.26f, 1288.9f, 171.61f }, 1.2156f, 2.5243f, -0.94149f, -2.7932f },
    { 0.060000f, { 853.02f, 2707.9f, 301.86f }, 1.5379f, 3.2380f, -1.1356f, -3.6119f },
    { 0.12000f, { 2192.6f, 6559.4f, 622.60f }, 1.9252f, 4.0815f, -1.3039f, -4.4316f },
    { 0.20000f, { 4407.8f, 13152.f, 1202.2f }, 2.2845f, 4.8428f, -1.3597f, -4.8511f },
    { 0.40000f, { 10483.f, 31672.f, 2962.3f }, 3.0168f, 6.3848f, -1.1740f, -4.4659f },
    { 0.57000f, { 15758.f, 47888.f, 4567.0f }, 3.5966f, 7.6523f, -1.0469f, -3.9518f },
    { 0.75000f, { 21353.f, 65161.f, 6299.5f }, 4.3113f, 9.0440f, -0.88569f, -3.3190f },
    { 0.94000f, { 27278.f, 83482.f, 8144.6f }, 5.1624f, 10.750f, -0.40250f, -1.6084f },
    { 1.0000f, { 29105.f, 89132.f, 8720.4f }, 5.5763f, 11.352f, 0.0000f, 0.0000f },
};

static f32 ground_sample(const ground_light_row_t *r, const eclipse_state_t *e) {
    f32 q = e->separation / (e->moon_ratio - 1);
    f32 z = fminf(q, 1), z2 = z * z;
    f32 vertical = e->separation > 0 ? e->moon_y / e->separation : 0;
    f32 tilt = r->tilt + f32_clamp(2 * (q - 1), 0, 1) * (r->outer_tilt - r->tilt);
    /* Fit to radial cuts of the transport integral. The field is smooth at
       the centre, steep at the edge. In the partial phase local flux takes over. */
    f32 excess = r->centre + z2 * (0.4f + 0.6f * z2 * z2) * (r->edge + tilt * vertical - r->centre);
    f32 local = r->clear[0] * e->visible_flux_rgb[0] + r->clear[1] * e->visible_flux_rgb[1] +
                r->clear[2] * e->visible_flux_rgb[2];
    return fmaxf(local + f32_clamp((4 - q) * 0.5f, 0, 1) * excess, SKY_NIGHT_LUX);
}

f32 sky_ground_lux(const eclipse_state_t *e) {
    const u32 last = sizeof ground_light / sizeof ground_light[0] - 1;
    f32 mu = e->sun_dir.y;
    if (mu < ground_light[0].mu) return SKY_NIGHT_LUX;
    u32 i = 1;
    while (i < last && mu > ground_light[i].mu) i++;
    const ground_light_row_t *lo = &ground_light[i - 1], *hi = &ground_light[i];
    f32 t = f32_clamp((mu - lo->mu) / (hi->mu - lo->mu), 0, 1);
    f32 a = ground_sample(lo, e), b = ground_sample(hi, e);
    return hi->mu < 0 ? a * powf(b / a, t) : a + t * (b - a);
}
