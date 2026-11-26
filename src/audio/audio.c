#include "audio/audio.h"
#include "core/assert.h"
#include "core/math.h"
#include "core/random.h"

#include <math.h>
#include <string.h>

/* Everything runs in blocks of BLOCK frames: slow things (envelopes, drifts,
   filter tunings, the score) are updated once per block and ramped linearly
   inside it. Oscillators are complex rotors, so the inner loops call no
   sin/exp. Each layer has its own clock and block cursor, so render-call
   sizes and the other layer's switches cannot change its samples. */
enum {
    BLOCK     = 32,
    LANES     = 8, /* oscillators per bank */
    BOWLS     = 8, /* a strike with every bowl still ringing is skipped */
    CRICKETS  = 5,
    LINES     = 8, /* reverb delay lines */
    MOD_LINES = 4, /* the first lines' lengths drift slowly */
    REFERENCE_RATE = 48000,
};

#define TAU_F (2 * PI_F32)
#define T60_LN 6.9077553f /* ln(1000): a T60 is 60 dB of amplitude decay */

/* Fades, seconds. */
#define ENTRY_S 6.0f
#define ON_S    3.0f
#define OFF_S   1.5f
#define WIND_FADE_S 2.0f
#define NIGHT_TAU_S 2.5f /* smooths a slider jump in the page's darkness */

/* ---- the bath --------------------------------------------------------------
   One static mode: D major pentatonic in just intonation over D3 = 146.832 Hz
   (equal-tempered D3 for A4 = 440 Hz). The drone holds D and A; the bowls are
   drawn from the whole set, the root and fifth most often. No melody, no
   pulse: strikes come at random, seconds apart, and their tails overlap. */
#define ROOT_HZ 146.832
static const struct {
    f64 ratio;
    u32 weight;
} BOWL_PITCH[] = {
    { 3.0 / 2, 2 }, { 5.0 / 3, 1 }, { 2.0, 3 },      { 9.0 / 4, 2 },
    { 5.0 / 2, 2 }, { 3.0, 3 },     { 10.0 / 3, 1 }, { 4.0, 2 },
};
enum { BOWL_PITCHES = sizeof BOWL_PITCH / sizeof BOWL_PITCH[0] };

/* A bowl's modes. A round bowl's modes come in near-degenerate pairs that its
   small asymmetries split by a fraction of a hertz, so they beat slowly
   (lanes 0-1 and 2-3). The near-octave and the higher single modes die away
   first and carry the strike's brightness. weight: amplitude at full
   brightness; decay: share of the bowl's T60; bright: how strongly the
   weight follows the strike's brightness. */
static const struct {
    f32 ratio, weight, decay, bright;
} MODE[LANES] = {
    { 1.000f, 1.00f, 1.00f, 0 },    { 1.000f, 0.70f, 1.00f, 0 },
    { 2.003f, 0.34f, 0.55f, 0.5f }, { 2.003f, 0.24f, 0.55f, 0.5f },
    { 2.760f, 0.10f, 0.16f, 1 },    { 3.007f, 0.12f, 0.30f, 1 },
    { 4.020f, 0.05f, 0.15f, 1 },    { 0, 0, 0, 0 },
};

#define BOWL_LEVEL   0.163f /* the fundamental's amplitude for a full strike */
#define BOWL_DRY     0.30f
#define BOWL_FREE    1e-6f  /* a bowl is freed 60 dB below its strike */
#define FIRST_STRIKE_S 1.8f

/* The drone: D3, A3, D4, A4, each a pair a few hundredths of a hertz apart,
   each lane swelling on its own slow cycle. */
static const struct {
    f32 ratio, offset_hz, level, period_s;
} DRONE[LANES] = {
    { 1.0f, -0.045f, 1.00f, 53 }, { 1.0f, 0.045f, 1.00f, 71 },
    { 1.5f, -0.060f, 0.60f, 89 }, { 1.5f, 0.060f, 0.60f, 61 },
    { 2.0f, -0.070f, 0.40f, 97 }, { 2.0f, 0.070f, 0.40f, 67 },
    { 3.0f, -0.050f, 0.16f, 79 }, { 3.0f, 0.050f, 0.16f, 113 },
};
#define DRONE_LEVEL 0.027f
#define DRONE_DRY   0.25f

/* ---- wind ------------------------------------------------------------------
   A low rush around the blossoms, with a little higher shrub rustle at the
   tops of gusts. Two fixed low-passes give the two colours; their difference
   puts the rustle above the rush with a soft, falling top. */
#define WIND_BODY_HZ 385.0f
#define WIND_SHRUB_HZ 1050.0f
#define WIND_BODY    0.425f
#define WIND_SHRUBS  0.25f
#define WIND_DRY     0.70f
#define WIND_SEND    0.16f
#define WIND_GUST_TAU_S 1.4f
#define WIND_BASE_TAU_S 9.0f

/* ---- crickets --------------------------------------------------------------
   The spring field cricket, Gryllus veletis (eastern North America, adult
   and singing in spring). A male's calling song is chirps of a few pulses;
   each pulse is one closing stroke of the wings, and the file-and-scraper
   escapement makes it a nearly pure tone at the harp's resonance.
   Measured (G. veletis, about 28 C; Bertram et al. 2013, PLoS ONE 8:e69247,
   table 1): carrier 5.05 +- 0.20 kHz (4.63-5.43), 3.6 pulses per chirp
   (2.7-4.7), pulse 16.1 ms, pulse period 53 ms (48-63), chirp 126 ms,
   interchirp 565 ms (372-852). The Singing Insects of North America
   (orthsoc.org/sina/488a.htm): 4-5 pulses (3-7), dominant 4.9 kHz. Pulse
   and chirp rates rise with temperature while the carrier stays (G. firmus,
   Pires & Hoy 1992); the eclipse's cooling is not modelled. During the 1932
   eclipse observers reported crickets calling in the false dusk
   (Wheeler et al. 1935); here each joins only past its own darkness
   threshold, after a hesitation, with short sparse bouts first. */
static const struct {
    f32 pan, distance_m, carrier_hz, pulse_ms, period_ms, chirp_s, threshold;
} CRICKET[CRICKETS] = {
    { -0.85f, 14, 4820, 16.0f, 52, 0.66f, 0.30f },
    { -0.35f, 24, 5120, 15.0f, 55, 0.74f, 0.55f },
    { 0.15f, 32, 4950, 17.0f, 50, 0.70f, 0.80f },
    { 0.55f, 18, 5300, 16.0f, 54, 0.81f, 0.45f },
    { 0.90f, 27, 4700, 15.5f, 57, 0.64f, 0.68f },
};
#define CRICKET_LEVEL  0.028f /* amplitude at 10 m */
#define CRICKET_SEND   0.002f /* diffuse share: the same at any distance */
#define CRICKET_H2     0.10f  /* second harmonic, -20 dB */
#define CRICKET_STOP   0.12f  /* hysteresis below the threshold */
static const u32 CRICKET_PULSES[] = { 3, 3, 4, 4, 4, 5 };

/* ---- the far-away room -----------------------------------------------------
   An 8-line feedback delay network (Householder feedback) after a pre-delay
   and two allpass diffusers a side. Damping in the loop shortens the highs'
   decay; the master low-pass stands for air absorption and the high-pass
   keeps phone speakers clear of rumble. */
static const f32 LINE_MS[LINES] = { 59.3f, 67.1f, 73.7f, 79.9f, 86.3f, 93.1f, 101.9f, 109.7f };
static const f32 MOD_HZ[MOD_LINES] = { 0.13f, 0.17f, 0.23f, 0.29f };
static const f32 ALLPASS_MS[4]     = { 5.3f, 3.7f, 5.9f, 4.1f };
#define MOD_MS       0.25f
#define PREDELAY_MS  28.0f
#define REVERB_T60_S 7.5f
#define DAMP_HZ      5500.0f
#define ALLPASS_GAIN 0.6f
#define REVERB_IN    0.25f
#define REVERB_OUT   0.56f
#define MASTER_HP_HZ 90.0f
#define MASTER_LP_HZ 3000.0f
#define CEILING      0.22f /* -13.2 dBFS */
#define CEILING_KNEE 0.01f
#define CEILING_RELEASE_S 1.5f

typedef struct {
    f32 re[LANES], im[LANES], c[LANES], s[LANES];
} bank_t;

typedef struct {
    bank_t osc;
    f32    env, attack_s, pan_l, pan_r, energy0;
    u64    age;
    bool   active;
} bowl_t;

typedef struct {
    f32 ic1, ic2;
} svf_t;

typedef struct {
    f32 a1, a2, a3;
} svf_coef_t;

typedef struct {
    f32  re, im, c, s, env, amp, chirp_gain;
    u64  chirp_at; /* the current or next chirp's first frame; UINT64_MAX: none */
    u32  period, plen, pulses, bout_left, hesitant;
    bool singing;
} cricket_t;

typedef struct {
    f32 *b;
    u32  len, p;
} allpass_t;

typedef struct {
    f32      *pre_l, *pre_r;
    u32       pre_p;
    allpass_t ap[4];
    f32      *line[LINES];
    u32       wp[LINES];
    f32       lp[LINES], mod_delay[MOD_LINES];
    f32       hp_l, hp_r, lp_l, lp_r, peak;
} audio_room_t;

typedef struct {
    bool enabled;
    u32 gain, rise; /* integer fade steps, 0 to the shared fade_frames */
    u64 frame;      /* frames generated by this layer */
    f32 out[BLOCK * 2];
    u32 out_pos;
    audio_room_t room;
} audio_layer_t;

struct audio {
    u32 rate, fade_frames;
    audio_layer_t music, sound;
    audio_room_t wind_room; /* independent tail for the Wind setting */

    /* Scratch buses shared by the two layers, filled for one block at a time. */
    f32 bus_l[BLOCK], bus_r[BLOCK], send_l[BLOCK], send_r[BLOCK], bug_l[BLOCK], bug_r[BLOCK];
    f32 mono[BLOCK];

    f32  night_in, night, night_k;
    bool wind_in;
    i32  wind_gain, wind_fade_frames;
    f32  wind_unit;

    bank_t drone;
    bowl_t bowl[BOWLS];
    u32    bowl_rng, last_pitch;
    u64    next_strike;
    f32    next_level;

    u32   noise_l, noise_r, wind_rng;
    svf_t body_l, body_r, shrub_l, shrub_r;
    svf_coef_t body_filter, shrub_filter;
    f32   wind_scale;
    f32   gust_target, gust1, gust2, gust_k, base_target, base, base_k;
    u64   gust_next, base_next;
    f32   wind_body, wind_shrubs; /* their amplitudes at the block start */

    cricket_t cricket[CRICKETS];
    u32       cricket_rng;

    u32 pre_len, cap[LINES], len[LINES];
    f32 fb[LINES], damp, hp_k, lp_k, peak_k;
};

/* ---- helpers --------------------------------------------------------------- */

static f32 smoothstep(f32 g) {
    /* Evaluate the shallow end as a complement to keep fades monotone. */
    if (g > 0.5f) {
        f32 h = 1 - g;
        return 1 - h * h * (3 - 2 * h);
    }
    return g * g * (3 - 2 * g);
}

/* Below -140 dB is zero: no subnormals in feedback. */
static f32 quiet(f32 x) {
    return fabsf(x) < 1e-7f ? 0 : x;
}

static u64 frames_of(const audio_t *m, f32 seconds) {
    return (u64)(seconds * (f32)m->rate + 0.5f);
}

/* Keep the room's delay times across device rates. Choosing new prime
   delays at each rate shifts the room's response to the pitched sources. */
static u32 room_frames(u32 reference_frames, u32 rate) {
    return (u32)(((u64)reference_frames * rate + REFERENCE_RATE / 2) / REFERENCE_RATE);
}

static u32 prime_at_least(u32 n) {
    for (;; n++) {
        bool prime = n > 1;
        for (u32 i = 2; i * i <= n && prime; i++)
            prime = n % i != 0;
        if (prime)
            return n;
    }
}

static svf_coef_t svf_lowpass(f32 hz, f32 rate) {
    f32 g = tanf(PI_F32 * hz / rate);
    f32 a1 = 1 / (1 + g * (g + 1.41421356f)); /* Butterworth damping */
    return (svf_coef_t){ a1, g * a1, g * g * a1 };
}

/* Zavalishin's trapezoidal state-variable filter, low-pass output. */
static f32 svf_tick(svf_t *f, const svf_coef_t *c, f32 x) {
    f32 v3 = x - f->ic2;
    f32 v1 = c->a1 * f->ic1 + c->a2 * v3;
    f32 v2 = f->ic2 + c->a2 * f->ic1 + c->a3 * v3;
    f->ic1 = 2 * v1 - f->ic1;
    f->ic2 = 2 * v2 - f->ic2;
    return v2;
}

static f32 noise(u32 *x) {
    return (f32)(i32)rng_next(x) * (1.0f / 2147483648.0f);
}

/* Eight rotors stepped together; out[n] is their sum times a gain ramped from
   g by dg per frame. */
static void bank_run(bank_t *b, f32 g, f32 dg, f32 *out) {
    f32 re[LANES], im[LANES], c[LANES], s[LANES];
    memcpy(re, b->re, sizeof re);
    memcpy(im, b->im, sizeof im);
    memcpy(c, b->c, sizeof c);
    memcpy(s, b->s, sizeof s);
    for (u32 n = 0; n < BLOCK; n++) {
        for (u32 k = 0; k < LANES; k++) {
            f32 x = re[k] * c[k] - im[k] * s[k];
            im[k] = re[k] * s[k] + im[k] * c[k];
            re[k] = x;
        }
        out[n] = (((re[0] + re[1]) + (re[2] + re[3])) + ((re[4] + re[5]) + (re[6] + re[7]))) * g;
        g += dg;
    }
    memcpy(b->re, re, sizeof re);
    memcpy(b->im, im, sizeof im);
}

static void rotor_set(f32 *c, f32 *s, f64 hz, f64 decay_per_frame, u32 rate) {
    f64 w = 2 * PI_F64 * hz / rate;
    *c = (f32)(decay_per_frame * cos(w));
    *s = (f32)(decay_per_frame * sin(w));
}

/* ---- set-up ----------------------------------------------------------------- */

static void reserve_room(audio_room_t *r, arena_t *arena) {
    r->pre_l = ARENA_NEW_N(arena, f32, (u32)(PREDELAY_MS * AUDIO_MAX_RATE / 1000) + 1);
    r->pre_r = ARENA_NEW_N(arena, f32, (u32)(PREDELAY_MS * AUDIO_MAX_RATE / 1000) + 1);
    for (u32 i = 0; i < 4; i++)
        r->ap[i].b = ARENA_NEW_N(arena, f32, (u32)(ALLPASS_MS[i] * AUDIO_MAX_RATE / 1000) + 1);
    /* Room for the next prime and for the modulation. */
    for (u32 i = 0; i < LINES; i++)
        r->line[i] = ARENA_NEW_N(arena, f32, (u32)(LINE_MS[i] * AUDIO_MAX_RATE / 1000) + 256);
}

audio_t *audio_create(arena_t *arena) {
    audio_t *m = ARENA_NEW(arena, audio_t); /* the arena zeroes */
    m->music.enabled = m->sound.enabled = m->wind_in = true;
    reserve_room(&m->music.room, arena);
    reserve_room(&m->sound.room, arena);
    reserve_room(&m->wind_room, arena);
    return m;
}

static void setup_room(const audio_t *m, audio_room_t *r) {
    for (u32 i = 0; i < 4; i++)
        r->ap[i].len = room_frames((u32)(ALLPASS_MS[i] * REFERENCE_RATE / 1000), m->rate);
    for (u32 i = 0; i < MOD_LINES; i++)
        r->mod_delay[i] = (f32)m->len[i];
}

static void setup(audio_t *m, u32 rate) {
    f32 fs  = (f32)rate;
    m->rate = rate;
    m->fade_frames = (u32)(ENTRY_S * fs);
    m->night_k = 1 - expf(-BLOCK / (NIGHT_TAU_S * fs));
    m->night   = m->night_in;
    m->wind_fade_frames = (i32)(WIND_FADE_S * fs);
    m->wind_unit = 1 / (f32)m->wind_fade_frames;
    m->wind_gain = m->wind_in ? m->wind_fade_frames : 0;

    m->pre_len = room_frames((u32)(PREDELAY_MS * REFERENCE_RATE / 1000), rate);
    for (u32 i = 0; i < LINES; i++) {
        u32 reference_len = prime_at_least((u32)(LINE_MS[i] * REFERENCE_RATE / 1000));
        m->len[i] = room_frames(reference_len, rate);
        m->cap[i] = m->len[i] + (i < MOD_LINES ? (u32)(MOD_MS * AUDIO_MAX_RATE / 1000) + 4 : 0);
        ASSERT(m->cap[i] <= (u32)(LINE_MS[i] * AUDIO_MAX_RATE / 1000) + 256);
        m->fb[i] = powf(10, -3.0f * (f32)m->len[i] / (fs * REVERB_T60_S));
    }
    m->music.rise = m->sound.rise = 1; /* six-second entry fade */
    m->music.out_pos = m->sound.out_pos = BLOCK;
    setup_room(m, &m->music.room);
    setup_room(m, &m->sound.room);
    setup_room(m, &m->wind_room);
    m->damp = 1 - expf(-TAU_F * DAMP_HZ / fs);
    m->hp_k = 1 - expf(-TAU_F * MASTER_HP_HZ / fs);
    m->lp_k = 1 - expf(-TAU_F * MASTER_LP_HZ / fs);
    m->peak_k = expf(-1 / (CEILING_RELEASE_S * fs));

    u32 seed = 0x9e3779b9u;
    for (u32 k = 0; k < LANES; k++) {
        f32 a = TAU_F * rng_unit(&seed);
        rotor_set(&m->drone.c[k], &m->drone.s[k], ROOT_HZ * DRONE[k].ratio + DRONE[k].offset_hz, 1.0, rate);
        m->drone.re[k] = cosf(a);
        m->drone.im[k] = sinf(a);
    }
    m->bowl_rng    = 0x2545f491u;
    m->last_pitch  = BOWL_PITCHES;
    m->next_strike = frames_of(m, FIRST_STRIKE_S);
    m->next_level  = 1;

    m->noise_l = 0x68e31da4u;
    m->noise_r = 0xb5297a4du;
    m->wind_rng = 0x1b56c4e9u;
    m->body_filter = svf_lowpass(WIND_BODY_HZ, fs);
    m->shrub_filter = svf_lowpass(WIND_SHRUB_HZ, fs);
    /* White noise's power per Hz falls as its sample rate rises. */
    m->wind_scale = sqrtf(fs / REFERENCE_RATE);
    m->gust_k = 1 - expf(-BLOCK / (WIND_GUST_TAU_S * fs));
    m->base_k = 1 - expf(-BLOCK / (WIND_BASE_TAU_S * fs));
    m->base = m->base_target = 0.6f;

    m->cricket_rng = 0x7f4a7c15u;
    for (u32 i = 0; i < CRICKETS; i++) {
        cricket_t *k = &m->cricket[i];
        rotor_set(&k->c, &k->s, CRICKET[i].carrier_hz, 1.0, rate);
        k->re       = 1;
        k->amp      = CRICKET_LEVEL * 10 / CRICKET[i].distance_m;
        k->period   = (u32)frames_of(m, CRICKET[i].period_ms / 1000);
        k->plen     = (u32)frames_of(m, CRICKET[i].pulse_ms / 1000);
        k->chirp_at = UINT64_MAX;
    }
}

static void set_layer_enabled(audio_layer_t *layer, bool enabled) {
    if (enabled == layer->enabled)
        return; /* the entry fade keeps its own rate */
    layer->enabled = enabled;
    layer->rise = (u32)(ENTRY_S / ON_S);
}

void audio_set_sound(audio_t *m, bool enabled) {
    set_layer_enabled(&m->sound, enabled);
}

void audio_set_music(audio_t *m, bool enabled) {
    set_layer_enabled(&m->music, enabled);
}

void audio_set_ambience(audio_t *m, f32 night, bool wind) {
    m->night_in = f32_clamp(night, 0, 1);
    m->wind_in  = wind;
}

/* ---- the score -------------------------------------------------------------- */

static void strike(audio_t *m, f32 level) {
    bowl_t *b = NULL;
    for (u32 i = 0; i < BOWLS && !b; i++)
        if (!m->bowl[i].active)
            b = &m->bowl[i];
    u32 *x = &m->bowl_rng;
    /* Draw the pitch even when skipping, so a full pool does not shift the score. */
    u32 total = 0;
    for (u32 i = 0; i < BOWL_PITCHES; i++)
        total += i == m->last_pitch ? 0 : BOWL_PITCH[i].weight;
    u32 pick = rng_next(x) % total, p = 0;
    for (;; p++) {
        u32 w = p == m->last_pitch ? 0 : BOWL_PITCH[p].weight;
        if (pick < w)
            break;
        pick -= w;
    }
    m->last_pitch = p;
    f32 u[8 + LANES];
    for (u32 i = 0; i < 8 + LANES; i++)
        u[i] = rng_unit(x);
    if (!b)
        return;

    f64  f0     = ROOT_HZ * BOWL_PITCH[p].ratio;
    f32  t60    = 26 * powf(220 / (f32)f0, 0.35f) * (0.85f + 0.3f * u[0]);
    bool swell  = u[1] < 0.25f; /* bowed rather than struck: slow and dark */
    f32  bright = swell ? 0.15f + 0.25f * u[2] : 0.45f + 0.55f * u[2];
    f32  amp    = BOWL_LEVEL * level * powf((f32)f0 / 293.66f, -0.3f) * powf(10, -0.4f * u[3]);
    f32  pan    = -0.7f + 1.4f * u[4];
    f32  beat[2] = { 0.3f + 0.6f * u[5], 0.8f + 1.4f * u[6] };
    b->attack_s = swell ? 0.15f + 0.2f * u[7] : 0.015f + 0.045f * u[7];
    b->pan_l    = cosf((pan + 1) * PI_F32 / 4);
    b->pan_r    = sinf((pan + 1) * PI_F32 / 4);
    b->energy0  = 0;
    for (u32 k = 0; k < LANES; k++) {
        f64 hz = f0 * MODE[k].ratio + (k < 4 ? (k % 2 ? 0.5 : -0.5) * beat[k / 2] : 0);
        f64 r  = MODE[k].decay > 0 ? exp(-T60_LN / (t60 * MODE[k].decay * m->rate)) : 0;
        rotor_set(&b->osc.c[k], &b->osc.s[k], hz, r, m->rate);
        f32 w = amp * MODE[k].weight * powf(bright, MODE[k].bright);
        f32 a = TAU_F * u[8 + k];
        b->osc.re[k] = w * cosf(a);
        b->osc.im[k] = w * sinf(a);
        b->energy0 += w * w;
    }
    b->env    = 0;
    b->age    = 0;
    b->active = true;
}

/* Strikes come seconds apart at random; now and then a softer second bowl
   answers the first. A slow tide (about six minutes) thins and thickens them. */
static void schedule(audio_t *m) {
    while (m->music.frame >= m->next_strike) {
        strike(m, m->next_level);
        u32 *x  = &m->bowl_rng;
        f32  t  = (f32)((f64)m->music.frame / m->rate);
        f32  tide = 0.5f + 0.5f * sinf(TAU_F * fmodf(t / 347.0f, 1.0f));
        f32  gap;
        if (m->next_level == 1 && rng_unit(x) < 0.18f) {
            gap           = 1.2f + 1.6f * rng_unit(x);
            m->next_level = 0.5f;
        } else {
            f32 mean      = 4 + 6 * (1 - tide);
            gap           = fminf(2.5f - mean * logf(1 - rng_unit(x)), 24);
            m->next_level = 1;
        }
        m->next_strike += frames_of(m, gap);
    }
}

static f32 cricket_env(const cricket_t *k, u64 f) {
    if (f < k->chirp_at)
        return 0;
    u64 d = f - k->chirp_at;
    u64 p = d / k->period;
    if (p >= k->pulses)
        return 0;
    u32 t = (u32)(d - p * k->period);
    if (t >= k->plen)
        return 0;
    f32 s = sinf(PI_F32 * (f32)t / (f32)k->plen);
    return s * s * k->chirp_gain * (p == 0 ? 0.75f : 1.0f);
}

/* The chirp after the one that began at frame `from`, or a pause and a new
   bout. A cricket that has just begun sings short, sparse bouts. */
static void next_chirp(audio_t *m, cricket_t *k, u32 i, u64 from) {
    u32 *x = &m->cricket_rng;
    f32  gap;
    if (k->bout_left) {
        k->bout_left--;
        gap = CRICKET[i].chirp_s * (0.88f + 0.24f * rng_unit(x)) * (k->hesitant ? 1.6f : 1.0f);
    } else {
        gap = k->hesitant ? rng_range(x, 4, 12) : rng_range(x, 2, 9);
        k->bout_left = k->hesitant ? 2 + rng_next(x) % 3 : 6 + rng_next(x) % 25;
        if (k->hesitant)
            k->hesitant--;
    }
    k->chirp_at   = from + frames_of(m, gap);
    k->pulses     = CRICKET_PULSES[rng_next(x) % (sizeof CRICKET_PULSES / sizeof CRICKET_PULSES[0])];
    k->chirp_gain = rng_range(x, 0.8f, 1.0f);
}

static void crickets_schedule(audio_t *m) {
    for (u32 i = 0; i < CRICKETS; i++) {
        cricket_t *k    = &m->cricket[i];
        f32        on   = CRICKET[i].threshold;
        bool       want = m->night > on || (k->singing && m->night > on - CRICKET_STOP);
        if (want && !k->singing && k->chirp_at == UINT64_MAX) {
            k->singing   = true;
            k->hesitant  = 2;
            k->bout_left = 0;
            /* A hesitation before the first chirp: the pause of a sparse bout. */
            next_chirp(m, k, i, m->sound.frame);
        } else if (!want && k->singing) {
            k->singing = false;
            if (m->sound.frame < k->chirp_at)
                k->chirp_at = UINT64_MAX; /* a chirp under way still finishes */
        }
        if (k->chirp_at != UINT64_MAX && m->sound.frame >= k->chirp_at + (u64)k->pulses * k->period) {
            if (k->singing)
                next_chirp(m, k, i, k->chirp_at);
            else
                k->chirp_at = UINT64_MAX;
        }
    }
}

static void ambience_control(audio_t *m) {
    m->night += (m->night_in - m->night) * m->night_k;

    u32 *x = &m->wind_rng;
    if (m->sound.frame >= m->gust_next) {
        f32 u = rng_unit(x);
        m->gust_target = u * sqrtf(u); /* lulls more often than gusts */
        m->gust_next   = m->sound.frame + frames_of(m, rng_range(x, 1.5f, 6.5f));
    }
    if (m->sound.frame >= m->base_next) {
        m->base_target = rng_range(x, 0.3f, 1.0f);
        m->base_next   = m->sound.frame + frames_of(m, rng_range(x, 15, 40));
    }
    m->gust1 += (m->gust_target - m->gust1) * m->gust_k;
    m->gust2 += (m->gust1 - m->gust2) * m->gust_k;
    m->base += (m->base_target - m->base) * m->base_k;

    crickets_schedule(m);
}

/* ---- the layers, one block at a time ------------------------------------------ */

static void drone(audio_t *m) {
    f32 t = (f32)((f64)m->music.frame / m->rate);
    for (u32 k = 0; k < LANES; k++) {
        /* Resetting each rotor to its swelling level also cancels rounding drift. */
        f32 phase = fmodf(t / DRONE[k].period_s + 0.137f * (f32)k, 1.0f);
        f32 level = DRONE_LEVEL * DRONE[k].level * (0.55f + 0.45f * sinf(TAU_F * phase));
        f32 scale = level / sqrtf(m->drone.re[k] * m->drone.re[k] + m->drone.im[k] * m->drone.im[k]);
        m->drone.re[k] *= scale;
        m->drone.im[k] *= scale;
    }
    bank_run(&m->drone, 1, 0, m->mono);
    for (u32 n = 0; n < BLOCK; n++) {
        f32 v = m->mono[n];
        m->bus_l[n] += v * DRONE_DRY;
        m->bus_r[n] += v * DRONE_DRY;
        m->send_l[n] += v;
        m->send_r[n] += v;
    }
}

static void bowls(audio_t *m) {
    for (u32 i = 0; i < BOWLS; i++) {
        bowl_t *b = &m->bowl[i];
        if (!b->active)
            continue;
        f32 t   = (f32)(b->age + BLOCK) / (f32)m->rate;
        f32 a   = t > 12 * b->attack_s ? 0 : expf(-t / b->attack_s);
        f32 env = (1 - a) * (1 - a);
        bank_run(&b->osc, b->env, (env - b->env) * (1.0f / BLOCK), m->mono);
        b->env = env;
        b->age += BLOCK;
        for (u32 n = 0; n < BLOCK; n++) {
            f32 l = m->mono[n] * b->pan_l, r = m->mono[n] * b->pan_r;
            m->bus_l[n] += l * BOWL_DRY;
            m->bus_r[n] += r * BOWL_DRY;
            m->send_l[n] += l;
            m->send_r[n] += r;
        }
        f32 energy = 0;
        for (u32 k = 0; k < LANES; k++)
            energy += b->osc.re[k] * b->osc.re[k] + b->osc.im[k] * b->osc.im[k];
        if (energy < b->energy0 * BOWL_FREE)
            b->active = false;
    }
}

static void wind(audio_t *m) {
    f32 w      = m->base * (0.35f + 0.65f * m->gust2);
    f32 body   = m->wind_scale * WIND_BODY * w * sqrtf(w);
    f32 shrubs = m->wind_scale * WIND_SHRUBS * w * w * w;
    f32 a = m->wind_body, da = (body - a) * (1.0f / BLOCK);
    f32 c = m->wind_shrubs, dc = (shrubs - c) * (1.0f / BLOCK);
    for (u32 n = 0; n < BLOCK; n++) {
        f32 xl = noise(&m->noise_l), xr = noise(&m->noise_r);
        f32 bl = svf_tick(&m->body_l, &m->body_filter, xl);
        f32 br = svf_tick(&m->body_r, &m->body_filter, xr);
        f32 sl = svf_tick(&m->shrub_l, &m->shrub_filter, xl) - bl;
        f32 sr = svf_tick(&m->shrub_r, &m->shrub_filter, xr) - br;
        /* A little common rush; the shrub rustle spreads wider in gusts. */
        f32 l = a * (bl + 0.15f * br) + c * sl;
        f32 r = a * (br + 0.15f * bl) + c * sr;
        m->bus_l[n] += l * WIND_DRY;
        m->bus_r[n] += r * WIND_DRY;
        m->send_l[n] += l * WIND_SEND;
        m->send_r[n] += r * WIND_SEND;
        a += da;
        c += dc;
    }
    m->wind_body   = body;
    m->wind_shrubs = shrubs;
}

static void crickets(audio_t *m) {
    for (u32 i = 0; i < CRICKETS; i++) {
        cricket_t *k   = &m->cricket[i];
        f32        env = cricket_env(k, m->sound.frame + BLOCK);
        if (env == 0 && k->env == 0)
            continue;
        f32 g = k->env * k->amp, dg = (env - k->env) * k->amp * (1.0f / BLOCK);
        f32 pl = cosf((CRICKET[i].pan + 1) * PI_F32 / 4), pr = sinf((CRICKET[i].pan + 1) * PI_F32 / 4);
        f32 re = k->re, im = k->im;
        for (u32 n = 0; n < BLOCK; n++) {
            f32 x = re * k->c - im * k->s;
            im    = re * k->s + im * k->c;
            re    = x;
            /* re^2 - im^2 is the carrier's second harmonic, cos 2wt. */
            f32 v = (re + CRICKET_H2 * (re * re - im * im)) * g;
            m->bug_l[n] += v * pl;
            m->bug_r[n] += v * pr;
            m->send_l[n] += v * (CRICKET_SEND / k->amp) * pl;
            m->send_r[n] += v * (CRICKET_SEND / k->amp) * pr;
            g += dg;
        }
        f32 norm = 1 / sqrtf(re * re + im * im);
        k->re    = re * norm;
        k->im    = im * norm;
        k->env   = env;
    }
}

static f32 allpass(allpass_t *a, f32 x) {
    f32 y      = a->b[a->p] - ALLPASS_GAIN * x;
    a->b[a->p] = quiet(x + ALLPASS_GAIN * y);
    a->p       = a->p + 1 == a->len ? 0 : a->p + 1;
    return y;
}

/* Each layer owns its room, filters and peak follower. Dry crickets join
   their room's output after the air's low-pass to keep their carrier. */
static void room(audio_t *m, audio_room_t *state, u64 frame, f32 out[BLOCK * 2]) {
    f32 t = (f32)((f64)(frame + BLOCK) / m->rate);
    f32 delay[MOD_LINES], step[MOD_LINES];
    for (u32 i = 0; i < MOD_LINES; i++) {
        f32 d = (f32)m->len[i] + MOD_MS / 1000 * (f32)m->rate * sinf(TAU_F * fmodf(MOD_HZ[i] * t, 1.0f));
        delay[i]        = state->mod_delay[i];
        step[i]         = (d - delay[i]) * (1.0f / BLOCK);
        state->mod_delay[i] = d;
    }
    for (u32 n = 0; n < BLOCK; n++) {
        f32 xl = state->pre_l[state->pre_p], xr = state->pre_r[state->pre_p];
        state->pre_l[state->pre_p] = m->send_l[n];
        state->pre_r[state->pre_p] = m->send_r[n];
        state->pre_p           = state->pre_p + 1 == m->pre_len ? 0 : state->pre_p + 1;
        xl = allpass(&state->ap[1], allpass(&state->ap[0], xl)) * REVERB_IN;
        xr = allpass(&state->ap[3], allpass(&state->ap[2], xr)) * REVERB_IN;

        f32 y[LINES], sum = 0;
        for (u32 i = 0; i < LINES; i++) {
            f32 v;
            if (i < MOD_LINES) {
                f32 r  = (f32)state->wp[i] - delay[i] + (f32)m->cap[i];
                u32 i0 = (u32)r;
                f32 fr = r - (f32)i0;
                /* The modulated delay is positive and below cap (the
                   setup reserves the full excursion at AUDIO_MAX_RATE).
                   With wp in [0, cap), r needs at most one wrap. */
                if (i0 >= m->cap[i])
                    i0 -= m->cap[i];
                u32 i1 = i0 + 1 == m->cap[i] ? 0 : i0 + 1;
                v      = state->line[i][i0] + fr * (state->line[i][i1] - state->line[i][i0]);
                delay[i] += step[i];
            } else {
                v = state->line[i][state->wp[i]];
            }
            state->lp[i] = quiet(state->lp[i] + m->damp * (v - state->lp[i]));
            y[i]     = state->lp[i];
            sum += y[i];
        }
        sum *= 2.0f / LINES;
        for (u32 i = 0; i < LINES; i++) {
            state->line[i][state->wp[i]] = quiet((y[i] - sum) * m->fb[i] + (i % 2 ? xr : xl));
            state->wp[i]             = state->wp[i] + 1 == m->cap[i] ? 0 : state->wp[i] + 1;
        }
        f32 wl = ((y[0] - y[1]) + (y[2] - y[3])) + ((y[4] - y[5]) + (y[6] - y[7]));
        f32 wr = ((y[0] + y[1]) - (y[2] + y[3])) + ((y[4] + y[5]) - (y[6] + y[7]));
        f32 l  = m->bus_l[n] + wl * REVERB_OUT;
        f32 r  = m->bus_r[n] + wr * REVERB_OUT;
        state->hp_l += (l - state->hp_l) * m->hp_k;
        state->hp_r += (r - state->hp_r) * m->hp_k;
        state->lp_l = quiet(state->lp_l + (l - state->hp_l - state->lp_l) * m->lp_k);
        state->lp_r = quiet(state->lp_r + (r - state->hp_r - state->lp_r) * m->lp_k);
        l = state->lp_l + m->bug_l[n];
        r = state->lp_r + m->bug_r[n];
        /* A slow-release peak follower with a smooth knee that approaches
           CEILING without flattening the tops of large peaks. */
        state->peak = fmaxf(fmaxf(fabsf(l), fabsf(r)), state->peak * m->peak_k);
        f32 excess = state->peak - (CEILING - CEILING_KNEE);
        f32 g = excess > 0 ? (CEILING - CEILING_KNEE * CEILING_KNEE / (CEILING_KNEE + excess)) / state->peak : 1;
        out[n * 2]     = l * g;
        out[n * 2 + 1] = r * g;
    }
    /* Clear inaudible residue in otherwise unbounded filter decays before
       it reaches the subnormal range during long pauses between chirps. */
    if (fabsf(state->hp_l) < 0x1p-100f) state->hp_l = 0;
    if (fabsf(state->hp_r) < 0x1p-100f) state->hp_r = 0;
    if (state->peak < 0x1p-100f) state->peak = 0;
}

static void clear_buses(audio_t *m) {
    memset(m->bus_l, 0, sizeof m->bus_l);
    memset(m->bus_r, 0, sizeof m->bus_r);
    memset(m->send_l, 0, sizeof m->send_l);
    memset(m->send_r, 0, sizeof m->send_r);
    memset(m->bug_l, 0, sizeof m->bug_l);
    memset(m->bug_r, 0, sizeof m->bug_r);
}

static void make_block(audio_t *m, audio_layer_t *layer) {
    clear_buses(m);
    if (layer == &m->music) {
        schedule(m);
        drone(m);
        bowls(m);
        room(m, &layer->room, layer->frame, layer->out);
    } else {
        i32 before = m->wind_gain;
        ambience_control(m);
        crickets(m);
        room(m, &layer->room, layer->frame, layer->out);
        i32 step = m->wind_in ? 1 : -1;
        i32 end = before + step * BLOCK;
        m->wind_gain = end < 0 ? 0 : end > m->wind_fade_frames ? m->wind_fade_frames : end;
        if (before > 0 || m->wind_gain > 0) {
            /* Wind has its own wet bus so its tail fades with Wind, too. */
            clear_buses(m);
            wind(m);
            f32 wet_and_dry[BLOCK * 2];
            room(m, &m->wind_room, layer->frame, wet_and_dry);
            for (u32 n = 0; n < BLOCK; n++) {
                f32 g = before == m->wind_gain ? 1 :
                        smoothstep(f32_clamp((f32)(before + step * (i32)(n + 1)) * m->wind_unit, 0, 1));
                layer->out[n * 2]     += g * wet_and_dry[n * 2];
                layer->out[n * 2 + 1] += g * wet_and_dry[n * 2 + 1];
            }
        }
    }
    layer->frame += BLOCK;
}

static void render_layer(audio_t *m, audio_layer_t *layer, f32 *out, u32 frames) {
    const u32 fall = (u32)(ENTRY_S / OFF_S);
    const f32 unit = 1.0f / (f32)m->fade_frames;
    for (u32 i = 0; i < frames && (layer->enabled || layer->gain != 0); i++) {
        if (layer->out_pos == BLOCK) {
            make_block(m, layer);
            layer->out_pos = 0;
        }
        if (layer->enabled) {
            layer->gain += layer->rise;
            if (layer->gain > m->fade_frames)
                layer->gain = m->fade_frames;
        } else {
            layer->gain = layer->gain > fall ? layer->gain - fall : 0;
        }
        f32 gain = smoothstep((f32)layer->gain * unit);
        out[i * 2]     += layer->out[layer->out_pos * 2] * gain;
        out[i * 2 + 1] += layer->out[layer->out_pos * 2 + 1] * gain;
        layer->out_pos++;
    }
}

void audio_render(audio_t *m, f32 *out, u32 frames, u32 device_rate) {
    if (!m->rate) {
        ASSERT(device_rate >= AUDIO_MIN_RATE && device_rate <= AUDIO_MAX_RATE);
        setup(m, device_rate);
    }
    ASSERT(device_rate == m->rate);
    memset(out, 0, frames * 2 * sizeof *out);
    /* The fade is after the room. At zero gain the layer's sample cursor
       and delay lines pause until it is switched on again. */
    render_layer(m, &m->music, out, frames);
    render_layer(m, &m->sound, out, frames);
}
