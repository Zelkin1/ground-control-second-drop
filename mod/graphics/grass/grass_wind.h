#ifndef GRASS_WIND_H
#define GRASS_WIND_H

#include "grass_ground.h"

// A blob is made of `GUST_CIRCLES` circles, at `MIN_CIRCLE_OFFSET` to `MIN_CIRCLE_OFFSET` +
// `CIRCLE_OFFSET_SPREAD` gust radii from its center, with radii of `MIN_CIRCLE_RADIUS` to
// `MIN_CIRCLE_RADIUS` + `CIRCLE_RADIUS_SPREAD` gust radii (`add_gust_circle`).
#define GUST_CIRCLES 5
// A 32 m block spans at most 2 x 2 gust cells, which `pick_block_gusts` widens by one cell on
// each side.
#define MAX_BLOCK_GUST_CELLS 16
#define MAX_BLOCK_GUST_CIRCLES (MAX_BLOCK_GUST_CELLS * GUST_CIRCLES)

// One circle of a gust blob, in gust lattice coordinates (gust cells). `strength` is the blob
// strength at this frame, from 0 to 1, the same for all circles of a blob.
typedef struct {
    float center_x;
    float center_y;
    float radius_squared;
    float strength;
} GustCircle;

typedef struct {
    GustCircle circles[MAX_BLOCK_GUST_CIRCLES];
    int circle_count;
} BlockGusts;

typedef struct {
    float wind_x;                             // unit map direction the wind blows toward
    float wind_y;
    float gust_lean_scale;
    float gust_offset_x;                      // gust lattice shift, in gust cells, wrapped
    float gust_offset_y;
    float gust_life;                          // game clock in gust lives, wrapped
    float flutter_offset;                     // flutter phase in turns, from 0 to 1
} GrassWind;

void read_grass_wind(GrassWind *wind, float gust_lean_scale);
void pick_block_gusts(const GrassWind *wind, BlockGusts *gusts, float block_min_x,
                      float block_min_y, float block_side);
float find_gust(const GrassWind *wind, const BlockGusts *gusts, float x, float y);

#endif
