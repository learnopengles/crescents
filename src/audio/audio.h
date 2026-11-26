#ifndef ECLIPSE_AUDIO_AUDIO_H
#define ECLIPSE_AUDIO_AUDIO_H

#include "core/arena.h"

/* The garden's sound, synthesised at run time: an endless generative sound
   bath (bowls over a soft drone, far away in a long reverb), soft wind under
   it, and a few distant crickets when the eclipse makes it dark. All state is
   reserved once, in audio_create. */
typedef struct audio audio_t;
/* The device rates audio_render takes; outside them there is no sound. */
enum { AUDIO_MIN_RATE = 32000, AUDIO_MAX_RATE = 96000 };
audio_t *audio_create(arena_t *arena);
/* Independent output fades, including the room tails. Both default on,
   with a six-second entry fade. Reapplying a setting preserves that fade. */
void audio_set_sound(audio_t *audio, bool enabled);
void audio_set_music(audio_t *audio, bool enabled);
/* night: 0 day .. 1 totality's dusk. wind: the scene's wind switch. Both are
   smoothed inside; the crickets start and stop one by one on their own time. */
void audio_set_ambience(audio_t *audio, f32 night, bool wind);
/* Interleaved stereo at device_rate, within AUDIO_MIN_RATE..AUDIO_MAX_RATE, fixed by the first call; that
   call's first frame starts a 6 s fade-in. The samples do not depend on how
   the calls are chunked. */
void audio_render(audio_t *audio, f32 *stereo, u32 frames, u32 device_rate);

#endif
