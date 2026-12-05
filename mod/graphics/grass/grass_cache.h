#ifndef GRASS_CACHE_H
#define GRASS_CACHE_H

// Ground cache of the grass build: for the grass blocks near the eye, it keeps the ground data of
// the first candidate tufts in each cell. Without the cache, the tuft build (grass.c) would look
// up this data again in every frame, and these lookups took most of the build time. The cached
// values stay valid while the ground version (`grass_read_ground_version`) stays the same; the
// lightmap and the ground heights are taken as fixed within a map. `grass_start_cache_frame` and
// `grass_find_block_cache` take no lock and must run on one thread while no build job runs. Each
// job then fills only the caches of the blocks it takes.

#include <stdint.h>

#include "grass_ground.h"

// Cells of one grass block, 16 x 16 (`BLOCK_CELLS` in grass.c).
#define CACHE_BLOCK_CELLS 256
// Candidates per cell with cached ground data, out of the 8 of `TUFTS_PER_CELL` (grass.c). At
// 100 % `grass_density`, the candidate share 0.5 stops each cell before its fifth candidate; at
// higher settings, the later candidates are looked up in each frame.
#define CACHED_CANDIDATES_PER_CELL 4
// Ground share of an entry that holds no data yet; the computed shares range from 0 to 1.
#define UNKNOWN_GROUND_SHARE (-1.0f)

// Ground data at the root of one candidate tuft, from `find_candidate_ground` (grass.c).
typedef struct {
    float ground_share;                // density of the lit ground times the slope share
    float height;                      // ground height, set only with a positive share
    const GroundSample *sample;        // NULL where `grass_find_ground_sample` finds none
} CachedGround;

// Cache of one grass block (`block_x`, `block_y`), counted in blocks from the map origin.
typedef struct {
    int block_x;
    int block_y;
    unsigned last_frame;        // last frame that `grass_find_block_cache` returned it
    // By cell, row by row from the lowest map corner of the block, then by candidate.
    CachedGround grounds[CACHE_BLOCK_CELLS][CACHED_CANDIDATES_PER_CELL];
} BlockCache;

// `grass_start_cache_frame` starts a new frame, before the `grass_find_block_cache` calls of that
// frame. When `ground_version` differs from the version of the cached values, it drops every
// cached block.
void grass_start_cache_frame(unsigned ground_version);

// `grass_find_block_cache` returns the cache of the grass block (`block_x`, `block_y`) and marks
// it as used in this frame. A block without a cache gets the slot that went unused the longest,
// with no data in its entries. It returns NULL outside the map, or when every slot is in use in
// this frame.
BlockCache *grass_find_block_cache(int block_x, int block_y);

// `grass_is_cached_ground_known` returns whether `cached` holds computed ground data.
static inline bool grass_is_cached_ground_known(const CachedGround *cached) {
    return cached->ground_share != UNKNOWN_GROUND_SHARE;
}

#endif
