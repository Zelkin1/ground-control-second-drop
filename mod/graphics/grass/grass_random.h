#ifndef GRASS_RANDOM_H
#define GRASS_RANDOM_H

#include <math.h>
#include <stdint.h>

#include "grass_ground.h"

// Cell hash: three large odd factors spread the cell coordinates and the salt across the bits
// (TODO: confirm their source), then the multiply and shift steps of the published "lowbias32"
// hash mix them. Random numbers come from the 32-bit xorshift generator with its published
// shifts. Other factors and shifts would mix the bits worse. `grass_next_random` keeps the top
// `RANDOM_BITS` bits; a float holds them exactly.
#define HASH_X_FACTOR 0x8da6b343u
#define HASH_Y_FACTOR 0xd8163841u
#define HASH_SALT_FACTOR 0xcb1ab31fu
#define HASH_MIX_FACTOR_1 0x7feb352du
#define HASH_MIX_FACTOR_2 0x846ca68bu
#define HASH_SHIFT_1 16
#define HASH_SHIFT_2 15
#define XORSHIFT_LEFT_1 13
#define XORSHIFT_RIGHT 17
#define XORSHIFT_LEFT_2 5
#define RANDOM_BITS 24


// `hash_cell` mixes the coordinates of a grass cell and `salt` into 32 well-spread bits. They
// start the random numbers of one tuft.
static uint32_t hash_cell(int32_t cell_x, int32_t cell_y, uint32_t salt) {
    uint32_t hash = (uint32_t)cell_x * HASH_X_FACTOR;
    hash ^= (uint32_t)cell_y * HASH_Y_FACTOR;
    hash ^= salt * HASH_SALT_FACTOR;
    hash ^= hash >> HASH_SHIFT_1;
    hash *= HASH_MIX_FACTOR_1;
    hash ^= hash >> HASH_SHIFT_2;
    hash *= HASH_MIX_FACTOR_2;
    hash ^= hash >> HASH_SHIFT_1;
    return hash;
}


// `grass_next_random` advances the xorshift `state` and returns a random number from 0 up to, but
// not including, 1.
static float grass_next_random(uint32_t *state) {
    *state ^= *state << XORSHIFT_LEFT_1;
    *state ^= *state >> XORSHIFT_RIGHT;
    *state ^= *state << XORSHIFT_LEFT_2;
    return (float)(*state >> (32u - RANDOM_BITS)) / (float)(1u << RANDOM_BITS);
}


// `grass_next_signed_random` advances the xorshift `state` and returns a random number from -1 up
// to, but not including, 1.
static inline float grass_next_signed_random(uint32_t *state) {
    return 2 * grass_next_random(state) - 1;
}


// `grass_find_patch_noise` returns the value noise at (`x`, `y`), in lattice cells, for the
// pattern `salt`: a level from 0 to 1 that changes smoothly over the map. The grass tufts take
// their color and size patches from it, and the detailed trees (trees.c) their color patches.
static inline float grass_find_patch_noise(float x, float y, uint32_t salt) {
    // The random levels at the four lattice corners around the point are blended with smooth
    // steps. `corners[row_index][column_index]` holds the level at the corner `row_index` cells
    // up along `y` and `column_index` cells along `x`.
    int corner_x = (int)floorf(x);
    int corner_y = (int)floorf(y);
    float x_share = grass_smooth_step(0, 1, x - (float)corner_x);
    float y_share = grass_smooth_step(0, 1, y - (float)corner_y);
    float corners[2][2];
    for (int row_index = 0; row_index < 2; row_index++) {
        for (int column_index = 0; column_index < 2; column_index++) {
            uint32_t state = hash_cell(corner_x + column_index, corner_y + row_index, salt);
            corners[row_index][column_index] = grass_next_random(&state);
        }
    }
    float low_row = corners[0][0] + x_share * (corners[0][1] - corners[0][0]);
    float high_row = corners[1][0] + x_share * (corners[1][1] - corners[1][0]);
    return low_row + y_share * (high_row - low_row);
}

#endif
