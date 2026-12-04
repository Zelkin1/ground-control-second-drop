#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "grass_cache.h"

// Grass block cache: a fixed pool holds the block caches, and a map-wide table gives the cache
// slot of each block. Once every slot is taken, a new block gets the slot that went unused the
// longest.
//
// The pool holds 1024 blocks, more than the about 850 visible blocks at the default 880 m grass
// range; at longer ranges, the blocks without a slot are built uncached. The map is taken as
// 6400 m wide from the origin, 200 blocks of 32 m (TODO: confirm the map size).
#define MAX_CACHED_BLOCKS 1024
#define MAP_BLOCK_SIDE 200
#define NO_SLOT (-1)                          // slot index of no slot

static BlockCache caches[MAX_CACHED_BLOCKS];
// Slot number of each block, by block y, then block x: the slot index + 1, or 0 for no slot. The
// zeroed table then gives no slot to any block.
static int16_t block_slots[MAP_BLOCK_SIDE][MAP_BLOCK_SIDE];
static int used_slot_count;                   // slots taken since the last drop, from index 0
static unsigned cache_frame;                  // number of the current frame
static unsigned cache_ground_version;         // ground version of the cached values


// `start_cache_frame` counts the frame and, after a ground change, clears the block table and
// takes back every slot. The entries of a slot are cleared when a block takes it.
void start_cache_frame(unsigned ground_version) {
    cache_frame++;
    if (ground_version == cache_ground_version)
        return;
    memset(block_slots, 0, sizeof block_slots);
    used_slot_count = 0;
    cache_ground_version = ground_version;
}


// `take_free_slot` returns the index of a slot for a new block: the next slot never taken, or else
// the slot that went unused the longest, which it removes from the block table. Returns `NO_SLOT`
// when every slot is in use this frame.
static int take_free_slot(void) {
    if (used_slot_count < MAX_CACHED_BLOCKS) {
        used_slot_count++;
        return used_slot_count - 1;
    }

    // A slot given out in this frame stays with its block; otherwise, two blocks of the frame
    // would share one cache.
    int oldest_index = NO_SLOT;
    for (int slot_index = 0; slot_index < MAX_CACHED_BLOCKS; slot_index++) {
        const BlockCache *cache = &caches[slot_index];
        bool is_in_use = cache->last_frame == cache_frame;
        bool is_older = oldest_index == NO_SLOT ||
                        cache->last_frame < caches[oldest_index].last_frame;
        if (!is_in_use && is_older)
            oldest_index = slot_index;
    }
    if (oldest_index != NO_SLOT) {
        const BlockCache *oldest = &caches[oldest_index];
        block_slots[oldest->block_y][oldest->block_x] = 0;
    }
    return oldest_index;
}


// `find_block_cache` looks up the slot of the block in the block table, and gives the block a
// new slot with cleared entries when it has none.
BlockCache *find_block_cache(int block_x, int block_y) {
    bool is_inside_x = block_x >= 0 && block_x < MAP_BLOCK_SIDE;
    bool is_inside_y = block_y >= 0 && block_y < MAP_BLOCK_SIDE;
    if (!is_inside_x || !is_inside_y)
        return NULL;

    // Block that already has a slot.
    int16_t *slot_number = &block_slots[block_y][block_x];
    if (*slot_number) {
        BlockCache *cache = &caches[*slot_number - 1];
        cache->last_frame = cache_frame;
        return cache;
    }

    // New slot, with every entry marked as holding no data.
    int slot_index = take_free_slot();
    if (slot_index == NO_SLOT)
        return NULL;
    BlockCache *cache = &caches[slot_index];
    cache->block_x = block_x;
    cache->block_y = block_y;
    cache->last_frame = cache_frame;
    for (int cell_index = 0; cell_index < CACHE_BLOCK_CELLS; cell_index++) {
        for (int tuft_index = 0; tuft_index < CACHED_CANDIDATES_PER_CELL; tuft_index++)
            cache->grounds[cell_index][tuft_index].ground_share = UNKNOWN_GROUND_SHARE;
    }
    *slot_number = (int16_t)(slot_index + 1);
    return cache;
}
