#include "tap.h"
#include "audio/audio.h"

#include <math.h>
#include <string.h>

enum {
    RATE = 32000,
    FADE_OFF = 3 * RATE / 2,
    FADE_ON = 3 * RATE,
    HOLD = RATE / 8,
    CHUNK = 997,
    BUFFER_FRAMES = 5 * 48000 + 1024,
};

static u8  g_backing[3][1u << 20];
static f32 g_out[2][BUFFER_FRAMES * 2];

static audio_t *fresh(u32 slot) {
    arena_t arena;
    arena_init(&arena, g_backing[slot], sizeof g_backing[slot]);
    return audio_create(&arena);
}

typedef enum { STEADY, FALLING, MUTED, RISING } fade_t;

/* A continuous solo render supplies the samples the switch should scale.
   Its clock runs only for the portion of the interval that is heard. */
static void solo(audio_t *reference, f32 *out, fade_t fade, u32 at, u32 count) {
    u32 end = fade == MUTED ? 0 : fade == FALLING ? FADE_OFF : at + count;
    u32 frames = end <= at ? 0 : end - at < count ? end - at : count;
    if (frames)
        audio_render(reference, out, frames, RATE);
    memset(out + frames * 2, 0, (count - frames) * 2 * sizeof *out);
}

static f64 fade_at(fade_t fade, u32 frame) {
    f64 x = 1;
    if (fade == FALLING)
        x = fmax(0, 1 - (f64)frame / FADE_OFF);
    if (fade == RISING)
        x = fmin(1, (f64)frame / FADE_ON);
    return fade == MUTED ? 0 : x * x * (3 - 2 * x);
}

static void test_audio_switches(void) {
    tap_begin("independent audio switches");
    const struct {
        u32 frames;
        fade_t bath, garden;
        const char *message;
    } stages[] = {
        { 6 * RATE + 7, STEADY, STEADY, "both default on and mix their solo renders" },
        { FADE_OFF + HOLD, FALLING, STEADY, "Music fades out while night ambience continues sample for sample" },
        { FADE_ON + HOLD, RISING, FALLING, "Music returns on its own clock while Sound fades out" },
        { FADE_OFF + HOLD, FALLING, MUTED, "both off reach exact silence after the fade" },
        { FADE_ON + HOLD, MUTED, RISING, "Sound returns on its own clock with Music still off" },
    };
    audio_t *mixed = fresh(0), *bath = fresh(1), *garden = fresh(2);
    audio_set_sound(bath, false);
    audio_set_music(garden, false);
    audio_set_ambience(mixed, 1.0f, true);
    audio_set_ambience(garden, 1.0f, true);
    static f32 out[3][CHUNK * 2];
    for (u32 s = 0; s < sizeof stages / sizeof stages[0]; s++) {
        fade_t music_fade = stages[s].bath, sound_fade = stages[s].garden;
        audio_set_music(mixed, music_fade == STEADY || music_fade == RISING);
        audio_set_sound(mixed, sound_fade == STEADY || sound_fade == RISING);
        bool matches = true;
        f64 power = 0;
        for (u32 at = 0; at < stages[s].frames;) {
            u32 n = stages[s].frames - at < CHUNK ? stages[s].frames - at : CHUNK;
            audio_render(mixed, out[0], n / 2, RATE);
            audio_render(mixed, out[0] + (n / 2) * 2, n - n / 2, RATE);
            solo(bath, out[1], music_fade, at, n);
            solo(garden, out[2], sound_fade, at, n);
            for (u32 i = 0; i < n; i++) {
                f64 a = fade_at(music_fade, at + i + 1), b = fade_at(sound_fade, at + i + 1);
                for (u32 c = 0; c < 2; c++) {
                    u32 j = i * 2 + c;
                    f64 sample = out[0][j];
                    if (a == 0 && b == 0)
                        matches &= sample == 0;
                    else
                        matches &= fabs(sample - (a * out[1][j] + b * out[2][j])) < 2e-7;
                    if (at + i >= stages[s].frames - HOLD)
                        power += sample * sample;
                }
            }
            at += n;
        }
        f64 rms = sqrt(power / (2 * HOLD));
        printf("# audio stage %u final RMS %.6f\n", s + 1, rms);
        TAP_OK(matches && (s == 3 ? rms == 0 : rms > 0.001), stages[s].message);
    }
}

static f64 power_at(const f32 *x, u32 frames, f64 hz, u32 rate);

static void test_wind_switch(void) {
    tap_begin("wind and crickets");
    audio_t *wind = fresh(0), *crickets = fresh(1);
    audio_set_music(wind, false);
    audio_set_music(crickets, false);
    audio_set_ambience(wind, 1.0f, true);
    audio_set_ambience(crickets, 1.0f, false);
    audio_render(wind, g_out[0], 4 * RATE + 3, RATE);
    audio_render(crickets, g_out[1], 4 * RATE + 3, RATE);
    f64 wind_power = 0;
    for (u32 i = 2 * RATE; i < 2 * 4 * RATE; i++) {
        f64 delta = g_out[0][i] - g_out[1][i];
        wind_power += delta * delta;
    }
    TAP_OK(sqrt(wind_power / (2 * 3 * RATE)) > 0.0003, "Wind adds audible ambience at night");

    /* A light breeze in sparse foliage should carry very little hiss.
       Sample short windows through the last two seconds of the entry. */
    enum { WINDOW = 512, WINDOWS = 8 };
    static f32 segment[WINDOW];
    f64 high = 0, total = 0;
    for (u32 w = 0; w < WINDOWS; w++) {
        u32 at = 2 * RATE + w * (2 * RATE - WINDOW) / (WINDOWS - 1);
        for (u32 n = 0; n < WINDOW; n++) {
            f64 hann = 0.5 - 0.5 * cos(2 * 3.14159265358979323846 * n / WINDOW);
            u32 i = 2 * (at + n);
            segment[n] = (f32)(hann * (g_out[0][i] - g_out[1][i]));
        }
        for (u32 k = 0; k <= WINDOW / 2; k++) {
            f64 hz = (f64)k * RATE / WINDOW;
            f64 power = power_at(segment, WINDOW, hz, RATE);
            if (k != 0 && k != WINDOW / 2)
                power *= 2; /* account for the negative frequencies */
            total += power;
            if (hz >= 2000)
                high += power;
        }
    }
    printf("# wind energy above 2 kHz %.2f%%\n", 100 * high / total);
    TAP_OK(high < 0.05 * total, "Wind keeps at least 95% of its energy below 2 kHz");

    /* Leave enough time for the two-second fade and a pending output block. */
    audio_set_ambience(wind, 1.0f, false);
    audio_render(wind, g_out[0], 3 * RATE, RATE);
    audio_render(crickets, g_out[1], 3 * RATE, RATE);
    f64 power = 0;
    bool matches = true;
    for (u32 i = 2 * (2 * RATE + 64); i < 2 * 3 * RATE; i++) {
        matches &= g_out[0][i] == g_out[1][i];
        power += (f64)g_out[1][i] * g_out[1][i];
    }
    printf("# crickets without wind RMS %.6f\n", sqrt(power / (2 * RATE - 128)));
    TAP_OK(matches && power > 0.01, "Wind off removes its room tail while crickets continue identically");
}

/* Power of x at hz (Goertzel). */
static f64 power_at(const f32 *x, u32 frames, f64 hz, u32 rate) {
    f64 k = 2 * cos(2 * 3.14159265358979323846 * hz / rate), s1 = 0, s2 = 0;
    for (u32 i = 0; i < frames; i++) {
        f64 s = x[i] + k * s1 - s2;
        s2    = s1;
        s1    = s;
    }
    return s1 * s1 + s2 * s2 - k * s1 * s2;
}

static void test_music_pitch(void) {
    tap_begin("music: pitch at the device rate");
    /* The drone's root is equal-tempered D3 for A4 = 440 Hz. */
    const f64 d3 = 440 * pow(2, -19.0 / 12);
    for (u32 r = 0; r < 2; r++) {
        u32 rate = r ? 44100 : 48000, from = 3 * rate, frames = 2 * rate;
        audio_t *m = fresh(0);
        audio_set_sound(m, false);
        for (u32 at = 0; at < from + frames; at += 1024)
            audio_render(m, g_out[0] + at * 2, 1024, rate);
        f32 *x = g_out[1]; /* the last 2 s, mono, Hann-windowed */
        for (u32 i = 0; i < frames; i++)
            x[i] = (f32)((0.5 - 0.5 * cos(2 * 3.14159265358979323846 * i / (frames - 1))) *
                         (g_out[0][(from + i) * 2] + g_out[0][(from + i) * 2 + 1]));
        /* The strongest line between 145.5 and 148 Hz, refined by a parabola. */
        f64 best = 0, hz = 0, p[3];
        for (f64 f = 145.5; f <= 148; f += 0.05) {
            f64 q = power_at(x, frames, f, rate);
            if (q > best) {
                best = q;
                hz   = f;
            }
        }
        for (u32 i = 0; i < 3; i++)
            p[i] = power_at(x, frames, hz + 0.05 * (i - 1.0), rate);
        hz += 0.025 * (p[0] - p[2]) / (p[0] - 2 * p[1] + p[2]);
        printf("# %u Hz: drone root measured %.3f Hz, D3 %.3f Hz\n", rate, hz, d3);
        TAP_OK(fabs(hz - d3) < 0.05, rate == 48000 ? "48 kHz: the drone sounds D3" : "44.1 kHz: the drone sounds D3");
    }
}

int main(void) {
    test_audio_switches();
    test_wind_switch();
    test_music_pitch();
    tap_end();
    return 0;
}
