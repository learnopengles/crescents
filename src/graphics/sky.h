#ifndef ECLIPSE_GRAPHICS_SKY_H
#define ECLIPSE_GRAPHICS_SKY_H

#include "graphics/gfx.h"

/* Sky tables in sky.glsl (RGBA16F):
   1. Transmittance to space by altitude and ray direction.
   2. Daylight scattered more than once, by altitude and sun elevation.
   3. Light gathered in the moon's shadow relative to daylight, by height
      and distance from the shadow axis.
   4. Sky luminance by viewing direction (kcd/m^2).
   5. Frame table. Texels 0 and 1 hold RGB sky illuminance on upward- and
      downward-facing surfaces (klx). Texel 0 includes the mean corona.
      Texel 2 holds direct solar illuminance on a sun-facing surface (klx).
      Frame texel 3 holds log2(exposure) in x and solar transmittance in yzw.
   Tables 1 and 2 are computed at startup. The partial sums for tables 3
   and 5 use RGBA32F. See docs/rendering.md for the light model. */

/* Rebuilds the eclipse-dependent tables when the eclipse, the solar filter or the debug
   flag changed. */
void sky_update(const gfx_frame_t *frame);
void sky_shutdown(void);

#endif
