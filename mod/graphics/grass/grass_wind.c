#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "mod.h"
#include "fast_math.h"
#include "gc_application.h"
#include "grass_random.h"
#include "grass_wind.h"

// Wind direction. Each terrain draw adds round(cloud speed · frame time · 12.5) to the cloud
// offset, in 1/256 map cells, and a map cell shows the cloud map entry at its x plus the offset
// (docs/game/drawing.md, "Terrain"). The cloud shadows then drift toward lower map x at
// cloud speed · 12.5 / 256 map cells per second, and the wind blows the same way.
#define CLOUD_DRIFT_X (-1.0f)        // map x part of the unit wind direction
// The gusts were tuned on W_MISSION8, and they travel at their speed there on all maps. The
// clouds there drift at about 27 m/s, with the .ENV cloud speed 45. TODO: confirm
// that the .ENV cloud speed is the one at terrain `+0x2c`.
#define GUST_SPEED_METERS_PER_SECOND 30.0f
// The dropship downwash pushes away from the ship. The push is strongest under the ship and fades
// to 0 at `DOWNWASH_RADIUS_METERS`.
#define DOWNWASH_RADIUS_METERS 120.0f
// A dropship visual notes its downwash at each of its updates (dropship_visual.c). A source that
// is not noted again fades out over this time, such as a called dropship held on the ground or a
// removed visual. Without the fade, the bent grass would stand up again in one frame.
#define DOWNWASH_FADE_SECONDS 1.5
// The largest push equals the push of one ship at 200% `dropship_downwash`, the setting maximum.
// Without the limit, the pushes of overlapping ships would add up to a lean that turns the grass
// tufts over.
#define MAX_DOWNWASH_PUSH 2.0f

// Gusts: lumpy blobs of similar size along and across the wind; a value noise would show thin
// stripes. The wind carries a lattice of square gust cells of `GUST_CELL_METERS`. Each cell
// holds one blob at a time, with a random center, radius and start. The blob swells over
// `GUST_RISE_SECONDS`, fades over `GUST_FALL_SECONDS`, then gives way to a new blob.
// Each blob is a cluster of circles spread up to one gust radius from its center. The cluster
// gives the blob an uneven outline. The lattice and the blob lives repeat every `GUST_PERIOD`
// cells and lives; the offsets of each frame can then wrap without a jump.
#define GUST_CELL_METERS 210.0f
#define GUST_RISE_SECONDS 4.0f
#define GUST_FALL_SECONDS 4.0f
#define GUST_LIFE_SECONDS (GUST_RISE_SECONDS + GUST_FALL_SECONDS)
#define MIN_GUST_RADIUS 0.18f        // in gust cells: 38 to 101 m with the spread
#define GUST_RADIUS_SPREAD 0.3f
#define GUST_PERIOD 1024        // a power of 2, for `GUST_MASK`
#define GUST_MASK (GUST_PERIOD - 1u)
#define GUST_PHASE_SALT 0x9e3779b9u        // hash salt of the blob start; any value
#define GUST_BLOB_SALT 0x7f4a7c15u         // hash salt of the blob shape; any value
#define MIN_CIRCLE_OFFSET 0.35f            // in gust radii
#define CIRCLE_OFFSET_SPREAD 0.65f
#define MIN_CIRCLE_RADIUS 0.55f
#define CIRCLE_RADIUS_SPREAD 0.45f
#define GUST_FIELD_SCALE 1.5f        // `k` in 1 - exp(-k · field), see `grass_find_gust`
// The equal rise and fall times are a mod choice. The blob strength rises over `GUST_RISE_SHARE`
// of its life and falls over the rest.
#define GUST_RISE_SHARE (GUST_RISE_SECONDS / GUST_LIFE_SECONDS)
#define QUARTER_TURN 0.25f        // a quarter sine turn, from 0 up to 1
#define FLUTTER_HERTZ 1.2f        // flutter rate of the tuft tops (grass_tuft.c)
// Farthest circle edge from the blob center, in gust radii.
#define MAX_CIRCLE_REACH                                                                          \
    (MIN_CIRCLE_OFFSET + CIRCLE_OFFSET_SPREAD + MIN_CIRCLE_RADIUS + CIRCLE_RADIUS_SPREAD)
// Widening of the block box in `grass_pick_block_gusts`, in gust cells. The gust coordinates reach
// about 1100 cells, where a float step is about 1e-4 cells, and the coordinates of a tuft root
// could round past the box by that much.
#define BLOCK_BOX_MARGIN 0.01f


// `add_gust_circle` adds to `gusts` one circle of the blob at (`center_x`, `center_y`) with the
// gust radius `radius` and the strength `strength`, at a random offset and size from
// `random_state`. A blob of several overlapping circles has a random shape instead of a clean
// oval.
static void add_gust_circle(BlockGusts *gusts, float center_x, float center_y, float radius,
                            float strength, uint32_t *random_state) {
    float angle_turns = grass_next_random(random_state);
    float offset =
        radius * (MIN_CIRCLE_OFFSET + CIRCLE_OFFSET_SPREAD * grass_next_random(random_state));
    float radius_random = grass_next_random(random_state);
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
        float distance_squared =
            find_box_distance_squared(box, circle->center_x, circle->center_y);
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


// `grass_pick_block_gusts` fills `gusts` with the blobs of this frame that can reach the grass
// block of side `block_side` with the lowest map corner (`block_min_x`, `block_min_y`), with the
// gust lattice shift in `wind`. Each gust cell gets its blob and the blob strength from hashes of
// the cell and of the blob life. A blob is left out when all its circles miss the block.
void grass_pick_block_gusts(const GrassWind *wind, BlockGusts *gusts, float block_min_x,
                            float block_min_y, float block_side) {
    // A circle reaches at most (1.0 + 1.0) times the largest gust radius of 0.48 cells from the
    // blob center: 0.96 cells. The gust cells under the block, and one more on each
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
            int32_t gust_cell_x = (int32_t)((uint32_t)cell_x & GUST_MASK);
            int32_t gust_cell_y = (int32_t)((uint32_t)cell_y & GUST_MASK);
            uint32_t phase_state = hash_cell(gust_cell_x, gust_cell_y, GUST_PHASE_SALT);
            float life = wind->gust_life + grass_next_random(&phase_state);
            float generation = floorf(life);
            uint32_t blob_salt = ((uint32_t)generation & GUST_MASK) ^ GUST_BLOB_SALT;
            uint32_t blob_state = hash_cell(gust_cell_x, gust_cell_y, blob_salt);
            if (gusts->circle_count + GUST_CIRCLES > MAX_BLOCK_GUST_CIRCLES)
                return;
            float radius = MIN_GUST_RADIUS + GUST_RADIUS_SPREAD * grass_next_random(&blob_state);
            float center_x = (float)cell_x + grass_next_random(&blob_state);
            float center_y = (float)cell_y + grass_next_random(&blob_state);

            // When all circles of a blob miss the block box, the blob adds 0 to the gust of every
            // tuft in the block (`grass_find_gust`), and the gusts stay the same without it. A
            // blob center farther than the circle reach skips the circles; otherwise, its circles
            // are tested.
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


// `grass_find_gust` returns the gust strength at the map position (`x`, `y`), from 0 to 1: the
// strongest of the blobs in `gusts`. In each blob, the cubic falloffs of the circles add up to a
// field, and 1 - exp(-k · field) turns it into a strength without a flat core and with gentle
// edges. In a preview script, about 13 % of the ground lay in a gust over half strength.
float grass_find_gust(const GrassWind *wind, const BlockGusts *gusts, float x, float y) {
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


// The last downwash noted by one dropship visual.
typedef struct {
    const void *source;        // the dropship visual; NULL in a slot never used
    float x;                   // map position under the ship
    float y;
    float strength;             // push under the ship, from 0 up to `MAX_DOWNWASH_PUSH`
    double game_seconds;        // game clock when the downwash was noted
} NotedDownwash;

// `noted_downwash` is written only on the main thread, by `grass_note_downwash`. The grass build
// worker threads read only the copy that `grass_read_wind` makes in `GrassWind`.
static NotedDownwash noted_downwash[MAX_DOWNWASH_SOURCES];
// The message about full slots is logged once. Without this flag, it would repeat at each update
// of each ship left out.
static bool is_slot_limit_logged;


// `find_downwash_age` returns the game time in seconds from the moment `noted` was stored up to
// `game_seconds`.
static double find_downwash_age(const NotedDownwash *noted, double game_seconds) {
    return game_seconds - noted->game_seconds;
}


// `is_downwash_fresh` returns true when `noted` holds a source, and its age `age_seconds` is
// below `DOWNWASH_FADE_SECONDS`. A negative age could come from a game clock that went back, and
// the slot then counts as free. TODO: confirm when the game clock goes back.
static bool is_downwash_fresh(const NotedDownwash *noted, double age_seconds) {
    return noted->source && age_seconds >= 0 && age_seconds < DOWNWASH_FADE_SECONDS;
}


// `read_downwash_sources` copies the fresh downwash sources with a positive strength into
// `wind`. Each strength fades linearly to 0 over `DOWNWASH_FADE_SECONDS` after it was noted.
static void read_downwash_sources(GrassWind *wind) {
    double game_seconds = gc_get_game_clock();
    wind->downwash_source_count = 0;
    for (int slot_index = 0; slot_index < MAX_DOWNWASH_SOURCES; slot_index++) {
        const NotedDownwash *noted = &noted_downwash[slot_index];
        double age_seconds = find_downwash_age(noted, game_seconds);
        if (!is_downwash_fresh(noted, age_seconds) || noted->strength <= 0)
            continue;
        float fade_share = 1 - (float)(age_seconds / DOWNWASH_FADE_SECONDS);
        wind->downwash_sources[wind->downwash_source_count] = (DownwashSource){
            .x = noted->x,
            .y = noted->y,
            .strength = noted->strength * fade_share,
        };
        wind->downwash_source_count++;
    }
}


// `wrap_gust_period` returns `cells` wrapped to the range from 0 up to `GUST_PERIOD`, where the
// gust lattice and the blob lives repeat.
static float wrap_gust_period(double cells) {
    double period = GUST_PERIOD;
    return (float)(cells - floor(cells / period) * period);
}


// `grass_note_downwash` stores the downwash of `source` at the map position (`x`, `y`), in the
// slot of `source` or else in a free slot, and logs each new source. A new source needs a positive
// strength. It is dropped while all `MAX_DOWNWASH_SOURCES` slots hold other fresh sources.
void grass_note_downwash(const void *source, float x, float y, float strength) {
    // Find the slot that `source` already holds, if any.
    double game_seconds = gc_get_game_clock();
    NotedDownwash *slot = NULL;
    for (int slot_index = 0; slot_index < MAX_DOWNWASH_SOURCES && !slot; slot_index++) {
        if (noted_downwash[slot_index].source == source)
            slot = &noted_downwash[slot_index];
    }

    // Each dropship visual notes its downwash from the start of its 400 m descent
    // (docs/game/dropships.md), with strength 0 until the ramp before touchdown. Without this
    // test, the ships still high up would fill the slots before the ships near the ground.
    bool is_new_source = !slot;
    if (is_new_source && strength <= 0)
        return;

    // A new source takes the first slot that holds no fresh source.
    for (int slot_index = 0; slot_index < MAX_DOWNWASH_SOURCES && !slot; slot_index++) {
        NotedDownwash *noted = &noted_downwash[slot_index];
        if (!is_downwash_fresh(noted, find_downwash_age(noted, game_seconds)))
            slot = noted;
    }
    if (!slot) {
        if (!is_slot_limit_logged)
            mod_write_log("grass: downwash: all %d sources in use, a dropship is left out",
                          MAX_DOWNWASH_SOURCES);
        is_slot_limit_logged = true;
        return;
    }
    if (is_new_source)
        mod_write_log("grass: downwash: dropship at (%.1f, %.1f)", x, y);
    *slot = (NotedDownwash){
        .source = source,
        .x = x,
        .y = y,
        .strength = strength,
        .game_seconds = game_seconds,
    };
}


// `grass_find_downwash` adds the pushes of the downwash sources at the map position (`x`, `y`).
// Each push points away from its source, with the source strength times the squared closeness,
// from 1 under the ship to 0 at `DOWNWASH_RADIUS_METERS`. The sum is at most `MAX_DOWNWASH_PUSH`.
DownwashPush grass_find_downwash(const GrassWind *wind, float x, float y) {
    DownwashPush push = {
        .x = 0,
        .y = 0,
    };
    float radius_squared = DOWNWASH_RADIUS_METERS * DOWNWASH_RADIUS_METERS;
    for (int source_index = 0; source_index < wind->downwash_source_count; source_index++) {
        const DownwashSource *source = &wind->downwash_sources[source_index];
        float x_offset = x - source->x;
        float y_offset = y - source->y;
        float distance_squared = x_offset * x_offset + y_offset * y_offset;
        // Right under the source, the push has no direction, and the division by the distance
        // would give infinite values.
        if (distance_squared >= radius_squared || distance_squared <= 0)
            continue;
        float closeness = 1 - distance_squared / radius_squared;
        float share = source->strength * closeness * closeness / sqrtf(distance_squared);
        push.x += share * x_offset;
        push.y += share * y_offset;
    }
    float push_length = sqrtf(push.x * push.x + push.y * push.y);
    if (push_length > MAX_DOWNWASH_PUSH) {
        float limit_scale = MAX_DOWNWASH_PUSH / push_length;
        push.x *= limit_scale;
        push.y *= limit_scale;
    }
    return push;
}


// `grass_read_wind` stores in `wind` the wind direction, the gust lean factor `gust_lean_scale`,
// the gust lattice shift, the gust life count and the flutter phase of this frame, from the game
// clock. It also copies the dropship downwash sources, faded over `DOWNWASH_FADE_SECONDS`. The
// gusts travel at `GUST_SPEED_METERS_PER_SECOND`.
void grass_read_wind(GrassWind *wind, float gust_lean_scale) {
    wind->wind_x = CLOUD_DRIFT_X;
    wind->wind_y = 0;
    wind->gust_lean_scale = gust_lean_scale;
    read_downwash_sources(wind);

    // The shift, life count and phase are computed from the double game clock and wrapped before
    // they become floats. In float, they would step visibly after some hours of play.
    double game_seconds = gc_get_game_clock();
    double travel_cells = game_seconds * GUST_SPEED_METERS_PER_SECOND / GUST_CELL_METERS;
    wind->gust_offset_x = wrap_gust_period(-wind->wind_x * travel_cells);
    wind->gust_offset_y = wrap_gust_period(-wind->wind_y * travel_cells);
    wind->gust_life = wrap_gust_period(game_seconds / GUST_LIFE_SECONDS);
    double flutter_turns = game_seconds * FLUTTER_HERTZ;
    wind->flutter_offset = (float)(flutter_turns - floor(flutter_turns));
}
