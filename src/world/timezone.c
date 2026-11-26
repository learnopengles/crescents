#include "world/timezone.h"

#include <math.h>

/* The legal time on 8 April 2024 along the central line, west to east.
   Each row holds up to its east longitude. A row without a name is open
   sea: nautical time, 15-degree bands centred on multiples of 15 degrees,
   whole hours (https://en.wikipedia.org/wiki/Nautical_time).

   Crossings use the project's central line (eclipse_central_at_ut) and
   OpenStreetMap boundaries. Samples 0.2 to 5 s apart in UT were placed in
   jurisdictions by Nominatim reverse geocoding. Crossings were bisected to
   0.25 s. Coasts and 12 nmi limits use the OSM coastline. Accuracy is about
   0.01 degree (0.02 at the -105.775 crossing).

   The Ley de los Husos Horarios (DOF, 28 Oct 2022, art. 5 I for the
   municipal exceptions) gives the year-round UTC-7 and UTC-6 zones and
   the adjoining seasonal UTC-5 zone. Seasonal offsets use daylight time
   from 10 March. Abbreviations follow timeanddate.com for the eclipse date. */
typedef struct {
    double      east_deg;
    i32         offset_min;
    const char *name;
} zone_row_t;

static const zone_row_t ROWS[] = {
    /* 22.907 N: nautical time gives way to UTC-7 at the 12 nmi limit
       (the coast is at -106.245). */
    { -106.385, 0, NULL },
    /* 23.561 N: UTC-7 to UTC-6. */
    { -105.775, -420, "MST" },
    /* 28.230 N: UTC-6 to UTC-5. The boundary at -103.350 uses UTC-6 on
       both sides. For two short UTC-5 crossings (-102.423 to -102.330
       and -102.178 to -101.986, 27.03 to 27.47 N), the table keeps the
       surrounding UTC-6 offset and changes the clock once at 28.230 N. */
    { -101.205, -360, "CST" },
    /* 38.631 N: UTC-5 to UTC-4. The crossing at -100.577 stays on UTC-5. */
    { -87.620, -300, "CDT" },
    /* 46.288 N: UTC-4 to UTC-3 (boundary meridian -67.781). */
    { -67.783, -240, "EDT" },
    /* 47.833 N: the internal waters keep UTC-3 up to the 12 nmi limit
       where UTC-2:30 begins (the coast is at -59.404). */
    { -59.677, -180, "ADT" },
    /* 48.65 N: UTC-2:30 gives way to nautical time at the 12 nmi limit
       (the coast is at -53.011). UTC-4 holds for about 5 s of the line
       before UTC-3 begins at -52.5. */
    { -52.69, -150, "NDT" },
    /* Nautical time continues through UTC-3, UTC-2 and UTC-1 to sunset
       at -20.3. The last row is a sentinel for the longitude lookup. */
    { 180.0, 0, NULL },
};

static const char *const NAUTICAL[25] = {
    "UTC−12", "UTC−11", "UTC−10", "UTC−9", "UTC−8", "UTC−7", "UTC−6", "UTC−5", "UTC−4",
    "UTC−3",  "UTC−2",  "UTC−1",  "UTC",   "UTC+1", "UTC+2", "UTC+3", "UTC+4", "UTC+5",
    "UTC+6",  "UTC+7",  "UTC+8",  "UTC+9", "UTC+10", "UTC+11", "UTC+12",
};

timezone_t timezone_on_central_line(double longitude) {
    double deg = longitude * (180.0 / acos(-1.0));
    const zone_row_t *row = ROWS;
    while (deg >= row->east_deg && row + 1 < ROWS + sizeof ROWS / sizeof ROWS[0])
        row++;
    if (row->name)
        return (timezone_t){ row->offset_min, row->name };
    int hours = (int)lround(deg / 15.0);
    hours     = hours < -12 ? -12 : hours > 12 ? 12 : hours;
    return (timezone_t){ hours * 60, NAUTICAL[hours + 12] };
}
