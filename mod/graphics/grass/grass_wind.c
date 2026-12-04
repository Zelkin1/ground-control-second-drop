#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "fast_math.h"
#include "game_entity.h"
#include "grass_random.h"
#include "grass_wind.h"

// Wind direction. Each terrain draw adds round(cloud speed · frame time · 12.5) to the cloud
// offset, in 1/256 map cells, and a map cell shows the cloud map entry at its x plus the offset
// (docs/game/drawing.md, "Terrain"). The cloud shadows then drift toward lower map x at
// cloud speed · 12.5 / 256 map cells per second, and the wind blows the same way.
#define CLOUD_DRIFT_X (-1.0f)                 // map x part of the unit wind direction
// The gusts travel at one speed on all maps, the speed that they had on W_MISSION8, where they
// were tuned. The clouds there drift at about 27 m/s, with the .ENV cloud speed 45. TODO: confirm
// that the .ENV cloud speed is the one at terrain `+0x2c`.
#define GUST_SPEED_METERS_PER_SECOND 30.0f

// Gusts: lumpy blobs of similar size along and across the wind; a value noise would show thin
// stripes. The wind carries a lattice of square gust cells of `GUST_CELL_METERS`. Each cell
// STALE: the fall now lasts as long as the rise
// holds one blob at a time, with a random center, radius and start. The blob swells over
// `GUST_RISE_SECONDS`, fades over the shorter `GUST_FALL_SECONDS`, then gives way to a new blob.
// Each blob is a cluster of circles spread up to one gust radius from its center, which gives it
// an uneven outline. The lattice and the blob lives repeat every `GUST_PERIOD` cells and lives;
// the offsets of each frame can then wrap without a jump.
#define GUST_CELL_METERS 210.0f
#define GUST_RISE_SECONDS 4.0f
#define GUST_FALL_SECONDS 4.0f
#define GUST_LIFE_SECONDS (GUST_RISE_SECONDS + GUST_FALL_SECONDS)
// STALE: 38 to 101 m with the 210 m gust cells
#define MIN_GUST_RADIUS 0.18f                // in gust cells: 25 to 67 m with the spread
#define GUST_RADIUS_SPREAD 0.3f
#define GUST_PERIOD 1024                      // a power of 2, for `GUST_MASK`
#define GUST_MASK (GUST_PERIOD - 1)
#define GUST_PHASE_SALT 0x9e3779b9u           // hash salt of the blob start; any value
#define GUST_BLOB_SALT 0x7f4a7c15u            // hash salt of the blob shape; any value
#define MIN_CIRCLE_OFFSET 0.35f               // in gust radii
#define CIRCLE_OFFSET_SPREAD 0.65f
#define MIN_CIRCLE_RADIUS 0.55f
#define CIRCLE_RADIUS_SPREAD 0.45f
#define GUST_FIELD_SCALE 1.5f                 // `k` in 1 - exp(-k · field), see `find_gust`
// STALE: rise and fall are both 4 s now, a user choice
// The rise and fall times are a mod choice: a gust that faded as slowly as it swelled looked to
// linger. The blob strength rises over `GUST_RISE_SHARE` of its life and falls over the rest.
#define GUST_RISE_SHARE (GUST_RISE_SECONDS / GUST_LIFE_SECONDS)
#define QUARTER_TURN 0.25f                    // a quarter sine turn, from 0 up to 1
#define FLUTTER_HERTZ 1.2f                    // flutter rate of the tuft tops (grass_tuft.c)
// Farthest circle edge from the blob center, in gust radii.
#define MAX_CIRCLE_REACH \
    (MIN_CIRCLE_OFFSET + CIRCLE_OFFSET_SPREAD + MIN_CIRCLE_RADIUS + CIRCLE_RADIUS_SPREAD)
// Widening of the block box in `pick_block_gusts`, in gust cells. The gust coordinates reach
// about 1100 cells, where a float step is about 1e-4 cells, and the coordinates of a tuft root
// could round past the box by that much.
#define BLOCK_BOX_MARGIN 0.01f


// `add_gust_circle` adds to `gusts` one circle of the blob at (`center_x`, `center_y`) with the
// gust radius `radius` and the strength `strength`, at a random offset and size from
// `random_state`. A blob of several overlapping circles has a random shape instead of a clean
// oval.
static void add_gust_circle(BlockGusts *gusts, float center_x, float center_y, float radius,
                            float strength, uint32_t *random_state) {
    float angle_turns = next_random(random_state);
    float offset = radius * (MIN_CIRCLE_OFFSET + CIRCLE_OFFSET_SPREAD * next_random(random_state));
    float radius_random = next_random(random_state);
    float circle_radius = radius * (MIN_CIRCLE_RADIUS + CIRCLE_RADIUS_SPREAD * radius_random);
    GustCircle *circle = &gusts->circles[gusts->circle_count];
    circle->center_x = center_x + offset * cosine_turns(angle_turns);
    circle->center_y = center_y + offset * sine_turns(angle_turns);
    circle->radius_squared = circle_radius * circle_radius;
    circle->strength = strength;
    gusts->circle_count++;
}


// A box in gust lattice coordinates (gust cells).
typedef struct {
    float min_x;
    float min_y;
    float max_x;
    float max_y;
} GustBox;


// `find_box_distance_squared` returns the squared distance from (`x`, `y`) to the nearest point
// of `box`, or 0 inside it.
static float find_box_distance_squared(const GustBox *box, float x, float y) {
    float x_gap = fmaxf(fmaxf(box->min_x - x, x - box->max_x), 0);
    float y_gap = fmaxf(fmaxf(box->min_y - y, y - box->max_y), 0);
    return x_gap * x_gap + y_gap * y_gap;
}


// `is_blob_in_box` returns true when one of the circles in `gusts` from `first_circle_index` to
// the end overlaps `box`.
static bool is_blob_in_box(const BlockGusts *gusts, int first_circle_index, const GustBox *box) {
    for (int circle_index = first_circle_index; circle_index < gusts->circle_count;
         circle_index++) {
        const GustCircle *circle = &gusts->circles[circle_index];
        float distance_squared = find_box_distance_squared(box, circle->center_x,
                                                           circle->center_y);
        if (distance_squared < circle->radius_squared)
            return true;
    }
    return false;
}


// `find_blob_strength` returns the blob strength at the share `life_share` of its life, from 0
// to 1: a quarter sine turn up to 1 over the rise, then a quarter cosine turn back to 0.
static float find_blob_strength(float life_share) {
    if (life_share < GUST_RISE_SHARE)
        return sine_turns(QUARTER_TURN * life_share / GUST_RISE_SHARE);
    float fall_share = (life_share - GUST_RISE_SHARE) / (1 - GUST_RISE_SHARE);
    return cosine_turns(QUARTER_TURN * fall_share);
}


// `pick_block_gusts` fills `gusts` with the blobs of this frame that can reach the grass block of
// side `block_side` whose lowest map corner is (`block_min_x`, `block_min_y`), with the gust
// lattice shift in `wind`. Each gust cell gets its blob and the blob strength from hashes of the
// cell and of the blob life. The blobs whose circles all miss the block are left out.
void pick_block_gusts(const GrassWind *wind, BlockGusts *gusts, float block_min_x,
                      float block_min_y, float block_side) {
    // A circle reaches at most (1.0 + 1.0) times the largest gust radius of 0.48 cells from the
    // blob center, which is 0.96 cells. The gust cells under the block, and one more on each
    // side, then hold every blob that can reach it.
    float low_x = block_min_x / GUST_CELL_METERS + wind->gust_offset_x;
    float low_y = block_min_y / GUST_CELL_METERS + wind->gust_offset_y;
    int first_x = (int)floorf(low_x) - 1;
    int first_y = (int)floorf(low_y) - 1;
    float high_x = low_x + block_side / GUST_CELL_METERS;
    float high_y = low_y + block_side / GUST_CELL_METERS;
    int last_x = (int)floorf(high_x) + 1;
    int last_y = (int)floorf(high_y) + 1;
    GustBox box = {
        .min_x = low_x - BLOCK_BOX_MARGIN,
        .min_y = low_y - BLOCK_BOX_MARGIN,
        .max_x = high_x + BLOCK_BOX_MARGIN,
        .max_y = high_y + BLOCK_BOX_MARGIN,
    };
    // Each cell starts its blob lives at its own random phase. The whole part of the life count
    // numbers the blob and picks its shape; the fraction gives a strength that rises from 0 to 1
    // and falls back to 0 over the life.
    gusts->circle_count = 0;
    for (int cell_y = first_y; cell_y <= last_y; cell_y++) {
        for (int cell_x = first_x; cell_x <= last_x; cell_x++) {
            uint32_t phase_state = hash_cell(cell_x & GUST_MASK, cell_y & GUST_MASK,
                                             GUST_PHASE_SALT);
            float life = wind->gust_life + next_random(&phase_state);
            float generation = floorf(life);
            uint32_t blob_salt = ((uint32_t)generation & GUST_MASK) ^ GUST_BLOB_SALT;
            uint32_t blob_state = hash_cell(cell_x & GUST_MASK, cell_y & GUST_MASK, blob_salt);
            if (gusts->circle_count + GUST_CIRCLES > MAX_BLOCK_GUST_CIRCLES)
                return;
            float radius = MIN_GUST_RADIUS + GUST_RADIUS_SPREAD * next_random(&blob_state);
            float center_x = cell_x + next_random(&blob_state);
            float center_y = cell_y + next_random(&blob_state);

            // A blob whose circles all miss the block box adds 0 to the gust of every tuft in the
            // block (`find_gust`), and the gusts stay the same without it. A blob center farther
            // than the circle reach skips the circles; otherwise, its circles are tested.
            float reach = MAX_CIRCLE_REACH * radius;
            if (find_box_distance_squared(&box, center_x, center_y) >= reach * reach)
                continue;
            float strength = find_blob_strength(life - generation);
            int first_circle_index = gusts->circle_count;
            for (int circle_index = 0; circle_index < GUST_CIRCLES; circle_index++)
                add_gust_circle(gusts, center_x, center_y, radius, strength, &blob_state);
            if (!is_blob_in_box(gusts, first_circle_index, &box))
                gusts->circle_count = first_circle_index;
        }
    }
}


// `find_gust` returns the gust strength at the map position (`x`, `y`), from 0 to 1: the
// strongest of the blobs in `gusts`. In each blob, the cubic falloffs of the circles add up to a
// field, and 1 - exp(-k · field) turns it into a strength without a flat core and with gentle
// edges. In a preview script, about 13 % of the ground lay in a gust over half strength.
float find_gust(const GrassWind *wind, const BlockGusts *gusts, float x, float y) {
    float gust_x = x / GUST_CELL_METERS + wind->gust_offset_x;
    float gust_y = y / GUST_CELL_METERS + wind->gust_offset_y;
    float gust = 0;
    for (int first_index = 0; first_index < gusts->circle_count; first_index += GUST_CIRCLES) {
        float field = 0;
        for (int circle_index = first_index; circle_index < first_index + GUST_CIRCLES;
             circle_index++) {
            const GustCircle *circle = &gusts->circles[circle_index];
            float x_offset = gust_x - circle->center_x;
            float y_offset = gust_y - circle->center_y;
            float distance_squared = x_offset * x_offset + y_offset * y_offset;
            float closeness = 1 - distance_squared / circle->radius_squared;
            if (closeness > 0)
                field += closeness * closeness * closeness;
        }
        // Out of reach of every circle, the blob adds 0 and needs no `exponential`.
        if (field <= 0)
            continue;
        float strength = gusts->circles[first_index].strength;
        gust = fmaxf(gust, strength * (1 - exponential(-GUST_FIELD_SCALE * field)));
    }
    return gust;
}


// `wrap_gust_period` returns `cells` wrapped to the range from 0 up to `GUST_PERIOD`, where the
// gust lattice and the blob lives repeat.
static float wrap_gust_period(double cells) {
    double period = GUST_PERIOD;
    return (float)(cells - floor(cells / period) * period);
}


// STALE: the lean factor is now `gust_lean_scale`, which scales only the gust lean
// `read_grass_wind` stores in `wind` the wind direction, the lean factor `wind_strength`, the gust
// lattice shift, the gust life count and the flutter phase of this frame, from the game clock.
// The gusts travel at `GUST_SPEED_METERS_PER_SECOND`.
void read_grass_wind(GrassWind *wind, float gust_lean_scale) {
    wind->wind_x = CLOUD_DRIFT_X;
    wind->wind_y = 0;
    wind->gust_lean_scale = gust_lean_scale;

    // The shift, life count and phase are computed from the double game clock and wrapped before
    // they become floats. In float, they would step visibly after some hours of play.
    double game_seconds = get_game_clock();
    double travel_cells = game_seconds * GUST_SPEED_METERS_PER_SECOND / GUST_CELL_METERS;
    wind->gust_offset_x = wrap_gust_period(-wind->wind_x * travel_cells);
    wind->gust_offset_y = wrap_gust_period(-wind->wind_y * travel_cells);
    wind->gust_life = wrap_gust_period(game_seconds / GUST_LIFE_SECONDS);
    double flutter_turns = game_seconds * FLUTTER_HERTZ;
    wind->flutter_offset = (float)(flutter_turns - floor(flutter_turns));
}
