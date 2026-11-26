#ifndef ECLIPSE_WORLD_TIMEZONE_H
#define ECLIPSE_WORLD_TIMEZONE_H

#include "core/types.h"

/* The legal time on 8 April 2024 along the eclipse's central line
   (world/eclipse.h), for the page's clock. */
typedef struct {
    i32         offset_min; /* local time minus UT */
    const char *name;       /* "CDT", "NDT"; at sea the nautical zone, "UTC−10" */
} timezone_t;

/* The offset and abbreviation at the given east longitude in radians.
   Longitude increases along the central line, so it identifies the interval. */
timezone_t timezone_on_central_line(double longitude);

#endif
