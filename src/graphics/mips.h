#ifndef ECLIPSE_GRAPHICS_MIPS_H
#define ECLIPSE_GRAPHICS_MIPS_H

#include "core/types.h"

/* Builds the mip chain of a square power-of-two image, at most
   GFX_TEXTURE_MAX_SIDE a side, of 2 or 4 channels. Level 0 is at `pixels`
   and each smaller level follows the one before. Each level is a 2x2 box
   filter of the one above in linear light, rounded once from 16 bits. With
   `srgb`, the first three of 4 channels are sRGB-encoded and alpha is linear.
   Returns the number of levels, level 0 included. */
i32 mips_build(u8 *pixels, i32 side, i32 channels, bool srgb);

#endif
