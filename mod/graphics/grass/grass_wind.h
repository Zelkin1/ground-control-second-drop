#ifndef GRASS_WIND_H
#define GRASS_WIND_H

#include "grass_ground.h"

// A blob is made of `GUST_CIRCLES` circles, at `MIN_CIRCLE_OFFSET` to `MIN_CIRCLE_OFFSET` +
// `CIRCLE_OFFSET_SPREAD` gust radii from its center, with radii of `MIN_CIRCLE_RADIUS` to
// `MIN_CIRCLE_RADIUS` + `CIRCLE_RADIUS_SPREAD` gust radii (`add_gust_circle`).
#define GUST_CIRCLES 5
// A 32 m block spans at most 2 x 2 gust cells, and `grass_pick_block_gusts` widens this range by
// one cell on each side.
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

// Dropship downwash sources kept at a time; the downwash of further ships is dropped. At a
// mission start, the dropships of the computer teams land at the same time as the player's ships.
// With fewer slots, they could take all of them. TODO: confirm the most dropships that land at
// once.
#define MAX_DOWNWASH_SOURCES 32

// One dropship downwash in the wind of a frame. `strength` is the push under the ship, faded
// toward 0 once the ship visual no longer notes its downwash.
typedef struct {
    float x;        // map position under the ship
    float y;
    float strength;
} DownwashSource;

typedef struct {
    float wind_x;        // unit map direction the wind blows toward
    float wind_y;
    float gust_lean_scale;
    float gust_offset_x;        // gust lattice shift, in gust cells, wrapped
    float gust_offset_y;
    float gust_life;             // game clock in gust lives, wrapped
    float flutter_offset;        // flutter phase in turns, from 0 to 1
    DownwashSource downwash_sources[MAX_DOWNWASH_SOURCES];        // copied by `grass_read_wind`
    int downwash_source_count;
} GrassWind;

// Downwash push at one map position, as a map direction scaled by the push strength. The grass
// draw multiplies it by the downwash lean of the tufts.
typedef struct {
    float x;
    float y;
} DownwashPush;

// `grass_read_wind` stores in `wind` the wind of this frame, computed from the game clock, the
// gust lean factor `gust_lean_scale`, and a copy of the dropship downwash sources. It must run on
// the main thread; the worker threads then read only `wind`.
void grass_read_wind(GrassWind *wind, float gust_lean_scale);
// `grass_pick_block_gusts` fills `gusts` with the gust blobs of this frame that can reach the
// grass block of side `block_side` with the lowest map corner (`block_min_x`, `block_min_y`).
void grass_pick_block_gusts(const GrassWind *wind, BlockGusts *gusts, float block_min_x,
                            float block_min_y, float block_side);
// `grass_find_gust` returns the gust strength at the map position (`x`, `y`), from 0 to 1. It
// reads only the blobs in `gusts`, and `grass_pick_block_gusts` must have filled them for the
// block that holds the position.
float grass_find_gust(const GrassWind *wind, const BlockGusts *gusts, float x, float y);
// `grass_find_downwash` returns the downwash push of the sources in `wind` at the map position
// (`x`, `y`). The push points away from each ship, fades to 0 at 120 m, and its length is at most
// 2. It is 0 when no source lies within 120 m.
DownwashPush grass_find_downwash(const GrassWind *wind, float x, float y);

#endif
