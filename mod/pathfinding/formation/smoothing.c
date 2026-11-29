#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sim.h"
#include "formation.h"

// Route smoothing turns the polyline route into a uniform cubic B-spline curve. Control points
// start evenly along the route. Where a curve position lacks clearance, nearby control points
// move away from the closest obstacle. Optionally, later passes then widen bends that are
// tighter than the squad can drive at full speed. The work runs in steps with a budget of
// clearance tests, which lets a caller spread one smoothing over several calls.
//
// All state is thread-local. The smoothing runs on worker threads too, one job per thread.

#define REROUTE_MAX_LENGTH_FACTOR 1.25f         // longest rerouted curve, relative to the route
#define CONTROL_SPACING_METERS 16.0f            // control point spacing on routes up to 8 km
#define CONTROL_SPARE_POINTS 8                  // room beyond `MAX_WAYPOINTS` for end repeats
#define CURVE_POSITION_SPACING_METERS 4.0f      // curve position spacing on routes up to 8 km
#define MAX_FULL_ROUTE_METERS 8000.0f           // longer routes get wider spacings
#define CURVE_PIECE_POINTS 4                    // control points that shape one cubic piece
#define START_REPEATS 3                         // copies of the route start among the controls
#define END_REPEATS 2                           // extra copies of the route end
#define FIXED_END_POINTS 3                      // control points at each end that never move
#define SMOOTHING_ITERATIONS 60                 // most displacement passes
#define BODY_PATIENCE_ITERATIONS 10             // passes before a blocked body can stop the job
#define BODY_MARGIN_METERS 0.5f                 // body clearance beyond the largest unit radius
#define PASSAGE_MIDDLE_MARGIN_METERS 0.25f      // margin in passages narrower than the formation
#define AWAY_SEARCH_MARGIN_METERS 1.0f          // obstacle search reach beyond target clearance
#define DISPLACEMENT_STEP_METERS 0.25f          // largest control point move per pass
#define DISPLACEMENT_SPREAD_METERS 64.0f        // route reach of one displacement on each side
#define DISPLACEMENT_FADE_METERS 80.0f          // distance at which a displacement fades to 0
#define WIDEN_ITERATIONS 40                     // most passes that move points to widen bends
#define WIDEN_STEP_FRACTION 0.5f
#define WIDEN_PATIENCE_ITERATIONS 30            // passes without a better curve before stopping
#define NO_BEST_ITERATION (-1)                  // no widened curve was better yet
#define WIDENING_SECOND_DERIVATIVE_GAIN 6.0f    // 1^2 + 2^2 + 1^2, see `widen_bends()`
#define BEND_STENCIL_METERS 8.0f                // reach of the points that measure curvature
#define TIGHTEN_STEP_FRACTION 0.5f              // of the way to the neighbors' midpoint
#define TIGHTEN_CURVATURE_FRACTION 0.9f         // of the widening curvature limit
#define TIGHTEN_MIN_MOVE_METERS 0.05f           // smaller tightening moves are skipped
#define TIGHTEN_MIN_GAIN_METERS 0.5f            // least shortening that counts as better

#define CLEARANCE_MEMO_START_BITS 14            // the memo starts with 2^14 entries
#define CLEARANCE_MEMO_MAX_LOAD 0.5f            // the memo doubles when half full
#define CLEARANCE_KEY_WORDS 4                   // point x, y and tangent x, y as raw bits
#define COS_CACHE_BITS 12
#define COS_CACHE_SIZE (1 << COS_CACHE_BITS)
#define HASH_BITS 32

// Multiplicative hashing with the xxHash32 primes 1 to 4. The top bits of each product index
// the table.
#define HASH_MULTIPLIER_X 2654435761u
#define HASH_MULTIPLIER_Y 2246822519u
#define HASH_MULTIPLIER_TANGENT_X 3266489917u
#define HASH_MULTIPLIER_TANGENT_Y 668265263u

// One slot of the direct-mapped cosine cache, keyed by the raw bits of the angle.
typedef struct {
    uint32_t angle_bits;
    bool is_used;
    float cosine;
} CosEntry;

// Settings of one smoothing job for the clearance tests and control point moves.
typedef struct {
    float position_spacing;             // distance between tested curve positions
    float body_clearance;               // radius that the largest unit body needs
    float formation_clearance;          // radius that the whole formation width needs
    int terrain_class;
    int displacement_spread;            // control points moved on each side of a position
    float displacement_fade_points;     // fade length, in control points
    int bend_stencil_positions;         // positions between the curvature points
} CurveClearance;

// A memoized clearance test of one curve position. The entry is valid only while its
// `generation` matches `clearance_generation`.
typedef struct {
    uint32_t key[CLEARANCE_KEY_WORDS];
    uint32_t generation;
    float wanted;                       // target clearance radius at the position
    bool is_body_clear;
    bool is_wanted_clear;
} ClearanceEntry;

typedef enum {
    SMOOTHING_DISPLACEMENTS,
    SMOOTHING_WIDENING,
    SMOOTHING_FINISHED,
} SmoothingPhase;

// State of the smoothing job of this thread, kept between `run_smoothing()` calls.
typedef struct {
    Squad *squad;
    CurveClearance clearance;
    SmoothingPhase phase;
    float total_length;                 // length of the polyline route
    float turn_radius;
    int control_count;
    int lead_in_control_count;          // control points up to the last lead-in point
    int curve_count;
    int displacement_iteration_index;
    bool has_clearance;                 // every position had full clearance in the last pass
    bool is_curve_clear;                // every position had body clearance in the last pass
    float max_curvature;
    float best_excess;                  // bend excess of the best curve so far
    float best_length;
    int max_cramped_count;              // positions without target clearance before widening
    int widening_iteration_index;
    int best_widening_iteration_index;
    bool is_widening;                   // the last widening pass still moved points
    uint32_t stamp_hash;                // `hash_stamped_cells()` when the memo was valid
} Smoothing;

static _Thread_local CosEntry *cos_cache;

// Open-addressing hash table of clearance tests, with `1 << clearance_memo_bits` entries.
// Raising `clearance_generation` empties it at once.
static _Thread_local ClearanceEntry *clearance_memo;
static _Thread_local int clearance_memo_bits;
static _Thread_local int clearance_memo_count;
static _Thread_local uint32_t clearance_generation;

// Clearance tests run on this thread, the unit of the `run_smoothing()` budget.
static _Thread_local int clearance_test_count;

static _Thread_local Smoothing smoothing;

// Control points: the displaced ones, the copy being widened, that copy before its last
// displacement pass, and the points that widening must leave in place.
static _Thread_local V2 *smoothing_control;
static _Thread_local V2 *widened_control;
static _Thread_local V2 *before_displacements;
static _Thread_local bool *is_frozen;

// Curve positions of the best curve so far and of the widened controls.
static _Thread_local V2 *smoothing_curve;
static _Thread_local V2 *widened_curve;


// `find_away_direction()` returns the unit vector from the closest blocked cell within
// `radius` to `point`, or a zero vector, which moves nothing, when no cell is that close.
static V2 find_away_direction(V2 point, float radius, int terrain_class) {
    float min_distance_squared = radius * radius;
    V2 closest = point;
    int min_cell_y = get_cell_coordinate(point.y - radius);
    int max_cell_y = get_cell_coordinate(point.y + radius);
    int min_cell_x = get_cell_coordinate(point.x - radius);
    int max_cell_x = get_cell_coordinate(point.x + radius);
    for (int cell_y = min_cell_y; cell_y <= max_cell_y; cell_y++) {
        for (int cell_x = min_cell_x; cell_x <= max_cell_x; cell_x++) {
            if (gc_get_cell(cell_x, cell_y) <= terrain_class)
                continue;
            V2 cell_point = get_closest_cell_point(cell_x, cell_y, point);
            float distance_squared = length_squared(sub(cell_point, point));
            if (distance_squared < min_distance_squared) {
                min_distance_squared = distance_squared;
                closest = cell_point;
            }
        }
    }

    V2 away = sub(point, closest);
    return get_direction(away, LENGTH_SQUARED_EPSILON, v2(0, 0));
}


// `compute_bspline_weights()` computes the four uniform cubic B-spline basis weights at
// `fraction` (0 to 1) within a curve piece, and their derivatives in `slopes`.
static void compute_bspline_weights(float fraction, float weights[CURVE_PIECE_POINTS],
                                    float slopes[CURVE_PIECE_POINTS]) {
    float fraction_squared = fraction * fraction;
    float fraction_cubed = fraction_squared * fraction;
    float rest = 1 - fraction;
    weights[0] = rest * rest * rest / 6;
    weights[1] = (3 * fraction_cubed - 6 * fraction_squared + 4) / 6;
    weights[2] = (-3 * fraction_cubed + 3 * fraction_squared + 3 * fraction + 1) / 6;
    weights[3] = fraction_cubed / 6;

    slopes[0] = -rest * rest / 2;
    slopes[1] = (3 * fraction_squared - 4 * fraction) / 2;
    slopes[2] = (-3 * fraction_squared + 2 * fraction + 1) / 2;
    slopes[3] = fraction_squared / 2;
}


// `evaluate_bspline()` returns the curve point at `fraction` within piece `piece_index`, shaped
// by the four control points from that index on, and writes the tangent (the derivative per
// piece) to `tangent`.
static V2 evaluate_bspline(const V2 *control, int piece_index, float fraction, V2 *tangent) {
    float weights[CURVE_PIECE_POINTS];
    float slopes[CURVE_PIECE_POINTS];
    compute_bspline_weights(fraction, weights, slopes);

    V2 point = v2(0, 0);
    *tangent = v2(0, 0);
    for (int weight_index = 0; weight_index < CURVE_PIECE_POINTS; weight_index++) {
        V2 control_point = control[piece_index + weight_index];
        point = add(point, mul(control_point, weights[weight_index]));
        *tangent = add(*tangent, mul(control_point, slopes[weight_index]));
    }
    return point;
}


// `read_float_bits()` returns the raw bits of `value`. `memcpy()` copies them without the
// undefined behavior of a pointer cast.
static uint32_t read_float_bits(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}


// `get_cached_cos()` returns `cosf(angle)` from a direct-mapped cache, where a new angle
// replaces the old entry in its slot. The cache is one of several speed-ups that leave the
// output unchanged. TODO: confirm how much time the cache alone saves.
static float get_cached_cos(float angle) {
    uint32_t bits = read_float_bits(angle);
    uint32_t hash = bits * HASH_MULTIPLIER_X;
    CosEntry *entry = &cos_cache[hash >> (HASH_BITS - COS_CACHE_BITS)];
    if (entry->is_used && entry->angle_bits == bits)
        return entry->cosine;
    entry->angle_bits = bits;
    entry->is_used = true;
    entry->cosine = cosf(angle);
    return entry->cosine;
}


// `displace_control_points()` moves the control points around a cramped curve position along
// `away`. `control_coordinate` locates the position among the control points. The move is
// `DISPLACEMENT_STEP_METERS` at the position and fades with a raised cosine over
// `displacement_fade_points`.
//
//   move
//   step |           .-'''-.
//        |       .-'    |    '-.
//      0 +----'---------+---------'----> control index
//           c - fade    c    c + fade      c = `control_coordinate`
//
//   Only the `displacement_spread` points on each side of `c` move.
//
static void displace_control_points(V2 *control, int control_count,
                                    const CurveClearance *clearance, float control_coordinate,
                                    V2 away) {
    int cramped_control_index = (int)control_coordinate;
    int first_index = cramped_control_index - clearance->displacement_spread;
    int last_index = cramped_control_index + clearance->displacement_spread;
    for (int control_index = first_index; control_index <= last_index; control_index++) {
        // The fixed end points keep the curve on the route start and end. The same test also
        // skips indexes outside the array.
        bool is_at_start = control_index < FIXED_END_POINTS;
        bool is_at_end = control_index >= control_count - FIXED_END_POINTS;
        if (is_at_start || is_at_end)
            continue;
        float d = fabsf(control_index - control_coordinate);        // distance in control points
        float unclamped_fraction = d / clearance->displacement_fade_points;
        float fade_fraction = fminf(1, unclamped_fraction);
        float fade = 0.5f * (1 + get_cached_cos(PI * fade_fraction));
        V2 displacement = mul(away, DISPLACEMENT_STEP_METERS * fade);
        control[control_index] = add(control[control_index], displacement);
    }
}


// `put_control_points()` places the control points along the route, at most `control_spacing`
// apart and on every route point, and returns their count. The route start appears three
// times and the route end three times (its own point and `END_REPEATS` copies); a uniform
// cubic B-spline passes through a point repeated three times.
//
//   route:     S -------------------- P ----------- E
//   controls:  S S S    c    c    c   P    c    c   E E E
//
static int put_control_points(const Squad *squad, float control_spacing, V2 *control,
                              int *lead_in_control_count) {
    int count = 0;
    for (int repeat_index = 0; repeat_index < START_REPEATS; repeat_index++) {
        control[count] = squad->route[0];
        count++;
    }

    // At `MAX_WAYPOINTS`, the rest of the route is dropped and the curve jumps to the end;
    // `CONTROL_SPARE_POINTS` leaves room for the end copies.
    *lead_in_control_count = 0;
    for (int point_index = 1; point_index < squad->route_count; point_index++) {
        if (count >= MAX_WAYPOINTS)
            break;
        V2 from = squad->route[point_index - 1];
        V2 segment = sub(squad->route[point_index], from);
        int pieces = (int)ceilf(len(segment) / control_spacing);
        for (int piece_index = 1; piece_index <= pieces; piece_index++) {
            if (count >= MAX_WAYPOINTS)
                break;
            float end_fraction = (float)piece_index / pieces;
            control[count] = add(from, mul(segment, end_fraction));
            count++;
        }
        if (point_index == squad->lead_in_point_count)
            *lead_in_control_count = count;
    }

    V2 route_end = squad->route[squad->route_count - 1];
    for (int repeat_index = 0; repeat_index < END_REPEATS; repeat_index++) {
        control[count] = route_end;
        count++;
    }
    return count;
}


// `find_wanted_clearance()` returns the target clearance radius at a curve position. It is the
// full formation clearance where the passage across the position fits the formation width.
// In narrower passages, it is the radius of a circle centered in the passage, but never less
// than the body clearance.
//
//   Cross section at `point`, facing along `tangent`, with right as given by `get_right()`:
//
//   wall |<---- left_free ---->o<---- right_free ---->| wall
//        |<------------- passage_width -------------->|
//
//   The circle centered in the passage has the radius `passage_width / 2` minus a margin.
//
static float find_wanted_clearance(V2 point, V2 tangent, const CurveClearance *clearance) {
    float formation_width = 2 * (clearance->formation_clearance + PASSAGE_MIDDLE_MARGIN_METERS);
    float wide_width = formation_width + FREE_DISTANCE_STEP_METERS;

    V2 direction = get_direction(tangent, LENGTH_SQUARED_EPSILON, v2(1, 0));
    V2 right = get_right(direction);
    V2 left = mul(right, -1);
    float ray_limit = fmaxf(LANE_MAX_DISTANCE_METERS, wide_width / 2);

    // Free space to the right that alone fits the formation width makes the left ray needless.
    float right_limit = fminf(wide_width, ray_limit);
    float right_free = measure_free_distance(point, right, clearance->terrain_class, right_limit);
    float right_clearance = right_free / 2 - PASSAGE_MIDDLE_MARGIN_METERS;
    if (right_clearance >= clearance->formation_clearance)
        return clearance->formation_clearance;

    // The left ray measures only what the passage still lacks.
    float left_limit = fminf(wide_width - right_free, ray_limit);
    float left_free = measure_free_distance(point, left, clearance->terrain_class, left_limit);
    float passage_width = right_free + left_free;
    float passage_clearance = passage_width / 2 - PASSAGE_MIDDLE_MARGIN_METERS;
    return clamp_float(passage_clearance, clearance->body_clearance,
                       clearance->formation_clearance);
}


// `test_position_clearance()` fills `entry` with the target clearance at a curve position and
// whether the target and body circles are clear.
static void test_position_clearance(V2 point, V2 tangent, const CurveClearance *clearance,
                                    ClearanceEntry *entry) {
    entry->wanted = find_wanted_clearance(point, tangent, clearance);
    entry->is_wanted_clear = is_circle_clear(point, entry->wanted, clearance->terrain_class);

    // The body circle is never larger than the target circle; it needs its own test only
    // when the target circle is blocked and larger.
    entry->is_body_clear = entry->is_wanted_clear;
    bool must_test_body = !entry->is_wanted_clear && entry->wanted > clearance->body_clearance;
    if (must_test_body)
        entry->is_body_clear = is_circle_clear(point, clearance->body_clearance,
                                               clearance->terrain_class);
}


// `start_clearance_generation()` empties the clearance memo by making all entries stale.
static void start_clearance_generation(void) {
    clearance_generation++;
    clearance_memo_count = 0;
}


// `hash_clearance_key()` hashes the four key words of a curve position.
static uint32_t hash_clearance_key(const uint32_t *key) {
    uint32_t point_hash = key[0] * HASH_MULTIPLIER_X ^ key[1] * HASH_MULTIPLIER_Y;
    uint32_t tangent_x_hash = key[2] * HASH_MULTIPLIER_TANGENT_X;
    uint32_t tangent_y_hash = key[3] * HASH_MULTIPLIER_TANGENT_Y;
    return point_hash ^ tangent_x_hash ^ tangent_y_hash;
}


// `find_clearance_entry()` returns the memo entry that holds `key`, or else the first stale
// entry on its probe path, where the key can be inserted. Linear probing steps to the next
// entry on each collision.
static ClearanceEntry *find_clearance_entry(const uint32_t *key) {
    uint32_t index_mask = (1u << clearance_memo_bits) - 1;
    uint32_t entry_index = hash_clearance_key(key) >> (HASH_BITS - clearance_memo_bits);
    size_t key_bytes = CLEARANCE_KEY_WORDS * sizeof *key;

    // The memo is at most half full and always has stale entries, which ends the loop.
    // Entries are never removed within a generation; a removal would break probe paths.
    while (true) {
        ClearanceEntry *entry = &clearance_memo[entry_index];
        bool is_stale = entry->generation != clearance_generation;
        if (is_stale || memcmp(entry->key, key, key_bytes) == 0)
            return entry;
        entry_index = (entry_index + 1) & index_mask;
    }
}


// `grow_clearance_memo()` doubles the memo and inserts the entries of the current generation
// again, as their positions depend on the table size.
static void grow_clearance_memo(void) {
    ClearanceEntry *old_memo = clearance_memo;
    int old_size = 1 << clearance_memo_bits;
    clearance_memo_bits++;
    clearance_memo = calloc((size_t)1 << clearance_memo_bits, sizeof *clearance_memo);
    for (int entry_index = 0; entry_index < old_size; entry_index++) {
        const ClearanceEntry *old_entry = &old_memo[entry_index];
        if (old_entry->generation != clearance_generation)
            continue;
        ClearanceEntry *new_entry = find_clearance_entry(old_entry->key);
        *new_entry = *old_entry;
    }
    free(old_memo);
}


// `find_position_clearance()` returns the clearance test of a curve position, from the memo or
// from a new test. Only new tests count toward `clearance_test_count`.
static const ClearanceEntry *find_position_clearance(V2 point, V2 tangent,
                                                     const CurveClearance *clearance) {
    // The key holds the exact bits. Only a position recomputed from unchanged control points
    // hits the memo, and its result then matches a new test.
    uint32_t key[CLEARANCE_KEY_WORDS] = {
        read_float_bits(point.x),
        read_float_bits(point.y),
        read_float_bits(tangent.x),
        read_float_bits(tangent.y),
    };
    ClearanceEntry *entry = find_clearance_entry(key);
    if (entry->generation == clearance_generation)
        return entry;

    // Growing moves the entries; the free entry is looked up again in the new table.
    float max_count = CLEARANCE_MEMO_MAX_LOAD * (1 << clearance_memo_bits);
    if (clearance_memo_count + 1 > max_count) {
        grow_clearance_memo();
        entry = find_clearance_entry(key);
    }
    entry->generation = clearance_generation;
    memcpy(entry->key, key, sizeof key);
    test_position_clearance(point, tangent, clearance, entry);
    clearance_memo_count++;
    clearance_test_count++;
    return entry;
}


// `start_smoothing_caches()` allocates the caches of this thread on first use and empties the
// clearance memo. The zeroed entries of a new memo hold generation 0, which the raised
// generation makes stale.
static void start_smoothing_caches(void) {
    if (clearance_memo == NULL) {
        clearance_memo_bits = CLEARANCE_MEMO_START_BITS;
        clearance_memo = calloc((size_t)1 << clearance_memo_bits, sizeof *clearance_memo);
        cos_cache = calloc(COS_CACHE_SIZE, sizeof *cos_cache);
    }
    start_clearance_generation();
}


// `round_up_to_int()` returns the smallest integer that is not below a positive `value`.
static int round_up_to_int(float value) {
    int truncated = (int)value;
    if ((float)truncated < value)
        return truncated + 1;
    return truncated;
}


// `displace_curve_clear()` samples the curve about every `position_spacing` into `curve`, and
// pushes the control points away from obstacles at each position without clearance. It
// returns whether all positions had full clearance; `is_curve_clear` reports body clearance.
static bool displace_curve_clear(V2 *control, int control_count, const CurveClearance *clearance,
                                 V2 *curve, int *curve_count, bool *is_curve_clear) {
    int terrain_class = clearance->terrain_class;
    bool has_clearance = true;
    *is_curve_clear = true;
    *curve_count = 0;
    int pieces = control_count - CURVE_PIECE_POINTS + 1;
    for (int piece_index = 0; piece_index < pieces; piece_index++) {
        // Each piece runs near the chord between its two middle control points, whose length
        // sets the number of positions.
        //
        //   control[piece_index] -- [start_index] ====== [end_index] -- [piece_index + 3]
        //                                       piece runs near here
        //
        int start_index = piece_index + 1;
        int end_index = piece_index + 2;
        V2 chord = sub(control[end_index], control[start_index]);
        float chord_length = len(chord);
        int count = 1;
        if (chord_length > 0)
            count = round_up_to_int(chord_length / clearance->position_spacing);
        for (int position_index = 0; position_index < count; position_index++) {
            // One entry stays free for the route end, which `finish_smoothing()` appends.
            if (*curve_count >= MAX_WAYPOINTS - 1)
                break;
            float fraction = (float)position_index / count;
            V2 tangent;
            V2 point = evaluate_bspline(control, piece_index, fraction, &tangent);
            curve[*curve_count] = point;
            (*curve_count)++;

            // The pushed control points already shape the later positions of this pass.
            const ClearanceEntry *test = find_position_clearance(point, tangent, clearance);
            if (test->is_body_clear && test->is_wanted_clear)
                continue;
            *is_curve_clear &= test->is_body_clear;
            has_clearance = false;
            float search_radius = test->wanted + AWAY_SEARCH_MARGIN_METERS;
            V2 away = find_away_direction(point, search_radius, terrain_class);
            float control_coordinate = start_index + fraction;
            displace_control_points(control, control_count, clearance, control_coordinate, away);
        }
    }
    return has_clearance;
}


// `measure_polygon_curvature()` returns the curvature of the control polygon at
// `control_index`, by the curvature formula |x' y'' - y' x''| / |r'|^3 with differences in
// place of derivatives. It writes the second difference, which points into the bend.
//
//                 here
//                 /|\
//                / | \        second difference = (before - here) + (after - here)
//               /  v  \       = 2 * (midpoint of `before` and `after` - `here`)
//         before         after
//
static float measure_polygon_curvature(const V2 *control, int control_index,
                                       V2 *second_difference) {
    V2 before = control[control_index - 1];
    V2 here = control[control_index];
    V2 after = control[control_index + 1];
    V2 d1 = mul(sub(after, before), 0.5f);        // central first difference
    *second_difference = add(sub(before, here), sub(after, here));
    float s = len(d1);                            // length of the first difference
    if (s < ROUTE_EPSILON_METERS)
        return 0;
    float bend = fabsf(det2(d1, *second_difference));
    return bend / (s * s * s);
}


// `widen_bends()` moves the free control points to spread each bend tighter than
// `max_curvature` over more points. It returns whether any point was that tight.
static bool widen_bends(V2 *control, int control_count, float max_curvature,
                        const bool *is_frozen) {
    static _Thread_local V2 *widening_steps;
    if (!widening_steps)
        widening_steps = malloc(sizeof(V2) * (MAX_WAYPOINTS + CONTROL_SPARE_POINTS));

    // Target step of each tight point: the share of its second difference that exceeds the
    // curvature limit.
    bool is_any_tight = false;
    int first_free_index = FIXED_END_POINTS;
    int end_free_index = control_count - FIXED_END_POINTS;
    for (int control_index = 0; control_index < control_count; control_index++) {
        widening_steps[control_index] = v2(0, 0);
        bool is_fixed = control_index < first_free_index || control_index >= end_free_index;
        if (is_fixed || is_frozen[control_index])
            continue;
        V2 d2;        // second difference at the point
        float curvature = measure_polygon_curvature(control, control_index, &d2);
        if (curvature <= max_curvature)
            continue;
        is_any_tight = true;
        float excess_fraction = (curvature - max_curvature) / curvature;
        widening_steps[control_index] = mul(d2, excess_fraction);
    }

    // Gradient step toward the targets: each point moves by twice its own target minus its
    // neighbors' targets, divided by the squared weights 1, -2, 1 of a second difference.
    float move_scale = WIDEN_STEP_FRACTION / WIDENING_SECOND_DERIVATIVE_GAIN;
    for (int control_index = first_free_index; control_index < end_free_index; control_index++) {
        if (is_frozen[control_index])
            continue;
        V2 before_step = widening_steps[control_index - 1];
        V2 after_step = widening_steps[control_index + 1];
        V2 neighbor_steps = add(before_step, after_step);
        V2 change = sub(mul(widening_steps[control_index], 2), neighbor_steps);
        control[control_index] = add(control[control_index], mul(change, move_scale));
    }
    return is_any_tight;
}


// `is_tighter_than_allowed()` tests whether the polygon curvature at `control_index` is above
// both `max_curvature` and `old_curvature`. A bend that was already tighter may stay so, as
// long as it does not get tighter.
static bool is_tighter_than_allowed(const V2 *control, int control_index, float max_curvature,
                                    float old_curvature) {
    V2 unused;
    float curvature = measure_polygon_curvature(control, control_index, &unused);
    return curvature > fmaxf(max_curvature, old_curvature);
}


// `tighten_bends()` moves each free control point halfway toward the midpoint of its
// neighbors, which straightens and shortens the curve. A move that would make the point or
// its neighbors tighter than allowed is undone. It returns whether any point moved.
static bool tighten_bends(V2 *control, int control_count, float max_curvature,
                          const bool *is_frozen) {
    bool has_moved = false;
    float min_move_squared = TIGHTEN_MIN_MOVE_METERS * TIGHTEN_MIN_MOVE_METERS;
    int end_free_index = control_count - FIXED_END_POINTS;
    for (int control_index = FIXED_END_POINTS; control_index < end_free_index; control_index++) {
        if (is_frozen[control_index])
            continue;
        V2 here = control[control_index];
        V2 neighbor_sum = add(control[control_index - 1], control[control_index + 1]);
        V2 to_midpoint = sub(mul(neighbor_sum, 0.5f), here);
        V2 move = mul(to_midpoint, TIGHTEN_STEP_FRACTION);
        if (length_squared(move) < min_move_squared)
            continue;

        // Curvatures at the point and its two neighbors, before and after the move.
        float old_curvatures[3];
        for (int offset = -1; offset <= 1; offset++) {
            V2 unused;
            int index = control_index + offset;
            old_curvatures[offset + 1] = measure_polygon_curvature(control, index, &unused);
        }
        control[control_index] = add(here, move);
        bool is_too_tight = false;
        for (int offset = -1; offset <= 1; offset++) {
            int index = control_index + offset;
            float old_curvature = old_curvatures[offset + 1];
            is_too_tight |= is_tighter_than_allowed(control, index, max_curvature, old_curvature);
        }
        if (is_too_tight)
            control[control_index] = here;
        else
            has_moved = true;
    }
    return has_moved;
}


// `measure_bend_excess()` sums, along the curve, how far the curvature exceeds
// `max_curvature`, times the step to the next position. The curvature at a position is that
// of the circle through it and the positions `stencil_positions` before and after it.
static float measure_bend_excess(const V2 *curve, int curve_count, float max_curvature,
                                 int stencil_positions) {
    float excess = 0;
    int end_index = curve_count - stencil_positions;
    for (int position_index = stencil_positions; position_index < end_index; position_index++) {
        V2 before = curve[position_index - stencil_positions];
        V2 here = curve[position_index];
        V2 after = curve[position_index + stencil_positions];
        V2 to_here = sub(here, before);
        V2 to_after = sub(after, before);
        // Circle through three points: curvature = 4 * triangle area / product of the sides.
        float sides = len(to_here) * len(sub(after, here)) * len(to_after);
        if (sides < ROUTE_EPSILON_METERS)
            continue;
        float curvature = 2 * fabsf(det2(to_here, to_after)) / sides;
        if (curvature <= max_curvature)
            continue;

        float step = len(sub(curve[position_index + 1], here));
        excess += (curvature - max_curvature) * step;
    }
    return excess;
}


// `count_cramped_positions()` returns how many inner curve positions lack the target
// clearance, and reports whether all of them have body clearance.
static int count_cramped_positions(const V2 *curve, int curve_count,
                                   const CurveClearance *clearance, bool *is_body_clear) {
    int count = 0;
    *is_body_clear = true;
    for (int position_index = 1; position_index < curve_count - 1; position_index++) {
        V2 point = curve[position_index];
        V2 tangent = sub(curve[position_index + 1], curve[position_index - 1]);
        const ClearanceEntry *test = find_position_clearance(point, tangent, clearance);
        if (!test->is_body_clear)
            *is_body_clear = false;
        if (!test->is_wanted_clear)
            count++;
    }
    return count;
}


// `allocate_smoothing_arrays()` allocates the point arrays of this thread on first use.
static void allocate_smoothing_arrays(void) {
    if (smoothing_control)
        return;
    size_t control_capacity = MAX_WAYPOINTS + CONTROL_SPARE_POINTS;
    smoothing_control = malloc(sizeof(V2) * control_capacity);
    widened_control = malloc(sizeof(V2) * control_capacity);
    before_displacements = malloc(sizeof(V2) * control_capacity);
    is_frozen = malloc(sizeof(bool) * control_capacity);
    smoothing_curve = malloc(sizeof(V2) * MAX_WAYPOINTS);
    widened_curve = malloc(sizeof(V2) * MAX_WAYPOINTS);
}


// `is_hairpin_curve()` tests whether the curve of a rerouting squad is more than
// `REROUTE_MAX_LENGTH_FACTOR` times as long as its polyline route; the route then keeps its
// corners. This guards against hairpin turns in reroutes around parked squads.
// TODO: confirm why only rerouting squads are tested.
static bool is_hairpin_curve(const Squad *squad) {
    if (!squad->is_rerouting)
        return false;
    float max_length = REROUTE_MAX_LENGTH_FACTOR * smoothing.total_length;
    float curve_length = measure_points_length(smoothing_curve, smoothing.curve_count);
    return curve_length > max_length;
}


// `finish_smoothing()` ends the job and replaces the squad route with the best curve, unless
// `is_hairpin_curve()` rejects it.
static void finish_smoothing(void) {
    Squad *squad = smoothing.squad;
    smoothing.phase = SMOOTHING_FINISHED;

    // The sampled positions stop short of the curve end; the exact route end closes the curve.
    smoothing_curve[smoothing.curve_count] = squad->route[squad->route_count - 1];
    smoothing.curve_count++;
    if (is_hairpin_curve(squad))
        return;
    memcpy(squad->route, smoothing_curve, sizeof(V2) * smoothing.curve_count);
    squad->route_count = smoothing.curve_count;
}


// `start_widening()` switches the job to the widening phase. It records the bend excess,
// length, and cramped position count of the displaced curve, which a widened curve must beat
// or keep.
static void start_widening(void) {
    float max_curvature = 1 / smoothing.turn_radius;
    int curve_count = smoothing.curve_count;
    bool is_first_body_clear = false;
    smoothing.max_curvature = max_curvature;
    int stencil_positions = smoothing.clearance.bend_stencil_positions;
    smoothing.best_excess = measure_bend_excess(smoothing_curve, curve_count, max_curvature,
                                                stencil_positions);
    smoothing.best_length = measure_points_length(smoothing_curve, curve_count);
    smoothing.max_cramped_count = count_cramped_positions(smoothing_curve, curve_count,
                                                          &smoothing.clearance,
                                                          &is_first_body_clear);
    memcpy(widened_control, smoothing_control, sizeof(V2) * smoothing.control_count);
    memset(is_frozen, 0, sizeof(bool) * smoothing.control_count);

    // The lead-in arc stays frozen; widening would otherwise move the route start away from
    // the current motion of the squad.
    for (int control_index = 0; control_index < smoothing.lead_in_control_count; control_index++)
        is_frozen[control_index] = true;
    smoothing.is_widening = true;
    smoothing.widening_iteration_index = 0;
    smoothing.best_widening_iteration_index = NO_BEST_ITERATION;
    smoothing.phase = SMOOTHING_WIDENING;
}


// `end_displacements()` ends the displacement phase. A curve without body clearance
// everywhere is dropped and the polyline route stays. Otherwise the job widens bends, if the
// `is_wide_bend_on` switch is on, or finishes.
static void end_displacements(void) {
    if (!smoothing.is_curve_clear) {
        smoothing.phase = SMOOTHING_FINISHED;
        return;
    }
    if (is_wide_bend_on)
        start_widening();
    else
        finish_smoothing();
}


// `run_displacement_iteration()` runs one displacement pass. The phase ends when the curve
// has full clearance or the passes run out. With the `is_smoothing_stop_on` switch, it also
// ends when the body still lacks clearance after `BODY_PATIENCE_ITERATIONS` passes.
static void run_displacement_iteration(void) {
    smoothing.has_clearance = displace_curve_clear(smoothing_control, smoothing.control_count,
                                                   &smoothing.clearance, smoothing_curve,
                                                   &smoothing.curve_count,
                                                   &smoothing.is_curve_clear);
    smoothing.displacement_iteration_index++;
    int iteration_count = smoothing.displacement_iteration_index;

    bool is_patience_over = iteration_count >= BODY_PATIENCE_ITERATIONS;
    bool is_hopeless = is_smoothing_stop_on && is_patience_over && !smoothing.is_curve_clear;
    bool is_out_of_iterations = iteration_count >= SMOOTHING_ITERATIONS;
    if (smoothing.has_clearance || is_out_of_iterations || is_hopeless)
        end_displacements();
}


// `is_better_curve()` tests whether a widened curve beats the best one: by a lower bend
// excess, or, with the `is_tight_bend_on` switch, by the same excess and a clearly shorter
// length.
static bool is_better_curve(float excess, float length) {
    if (excess < smoothing.best_excess)
        return true;
    bool is_shorter = length < smoothing.best_length - TIGHTEN_MIN_GAIN_METERS;
    return is_tight_bend_on && excess <= smoothing.best_excess && is_shorter;
}


// `run_widening_iteration()` widens (and optionally tightens) the bends of the widened control
// points, restores clearance with a displacement pass, and keeps the resulting curve if it is
// better and no more cramped than the displaced curve.
static void run_widening_iteration(void) {
    // After `WIDEN_ITERATIONS`, or once no point moves, only displacement passes run, until the
    // curve has clearance again.
    int control_count = smoothing.control_count;
    float max_curvature = smoothing.max_curvature;
    bool has_steps_left = smoothing.widening_iteration_index < WIDEN_ITERATIONS;
    bool may_widen = smoothing.is_widening && has_steps_left;
    if (may_widen)
        smoothing.is_widening = widen_bends(widened_control, control_count, max_curvature,
                                            is_frozen);
    else
        smoothing.is_widening = false;
    // Tightening keeps bends below a lower limit than widening; otherwise it could undo the
    // widening.
    if (may_widen && is_tight_bend_on) {
        float tight_curvature = TIGHTEN_CURVATURE_FRACTION * max_curvature;
        smoothing.is_widening |= tighten_bends(widened_control, control_count, tight_curvature,
                                               is_frozen);
    }

    // Points that the displacement moves stay frozen from then on. TODO: confirm that widening
    // would otherwise push them back toward the obstacles.
    size_t control_bytes = sizeof(V2) * control_count;
    memcpy(before_displacements, widened_control, control_bytes);
    int widened_count = 0;
    bool is_widened_clear = false;
    const CurveClearance *clearance = &smoothing.clearance;
    bool has_widened_clearance = displace_curve_clear(widened_control, control_count, clearance,
                                                      widened_curve, &widened_count,
                                                      &is_widened_clear);
    for (int control_index = 0; control_index < control_count; control_index++) {
        V2 displacement = sub(widened_control[control_index], before_displacements[control_index]);
        if (length_squared(displacement) > 0)
            is_frozen[control_index] = true;
    }

    // A better curve must keep body clearance everywhere and lose no target clearance.
    // `length` is needed only for the tightening test.
    float excess = measure_bend_excess(widened_curve, widened_count, max_curvature,
                                       clearance->bend_stencil_positions);
    float length = 0;
    if (is_tight_bend_on)
        length = measure_points_length(widened_curve, widened_count);
    if (is_better_curve(excess, length)) {
        bool is_body_clear = false;
        int cramped_count = count_cramped_positions(widened_curve, widened_count, clearance,
                                                    &is_body_clear);
        if (is_body_clear && cramped_count <= smoothing.max_cramped_count) {
            smoothing.best_excess = excess;
            smoothing.best_length = length;
            memcpy(smoothing_curve, widened_curve, sizeof(V2) * widened_count);
            smoothing.curve_count = widened_count;
            smoothing.best_widening_iteration_index = smoothing.widening_iteration_index;
        }
    }

    // Stop when nothing moves and the curve has clearance, when no better curve came for
    // `WIDEN_PATIENCE_ITERATIONS` passes, or when the passes run out.
    int best_index = smoothing.best_widening_iteration_index;
    int stale_count = smoothing.widening_iteration_index - best_index;
    bool is_stale = stale_count >= WIDEN_PATIENCE_ITERATIONS;
    smoothing.widening_iteration_index++;
    bool has_ended = !smoothing.is_widening && has_widened_clearance;
    int max_count = WIDEN_ITERATIONS + SMOOTHING_ITERATIONS;
    bool is_out_of_iterations = smoothing.widening_iteration_index >= max_count;
    if (has_ended || is_stale || is_out_of_iterations)
        finish_smoothing();
}


// `begin_smoothing()` starts the smoothing job of this thread for the squad route; then
// `run_smoothing()` does the work. `half_width` is half the formation width, and
// `full_speed_min_radius` the smallest turn radius that units can drive at full speed.
void begin_smoothing(Squad *squad, float max_radius, float half_width, float full_speed_min_radius,
                     int terrain_class) {
    // Spacings grow on routes longer than `MAX_FULL_ROUTE_METERS`; otherwise the control
    // points and curve positions would reach their array limits and cut the curve short.
    start_smoothing_caches();
    allocate_smoothing_arrays();
    float total_length = measure_points_length(squad->route, squad->route_count);
    float length_scale = fmaxf(1, total_length / MAX_FULL_ROUTE_METERS);
    float control_spacing = CONTROL_SPACING_METERS * length_scale;
    float position_spacing = CURVE_POSITION_SPACING_METERS * length_scale;
    int lead_in_control_count;
    int control_count = put_control_points(squad, control_spacing, smoothing_control,
                                           &lead_in_control_count);

    // The route runs through the formation middle. A route radius of `full_speed_min_radius +
    // half_width` keeps the inner formation edge on a radius that units can drive at full speed.
    smoothing = (Smoothing){
        .squad = squad,
        .clearance = {
            .position_spacing = position_spacing,
            .body_clearance = max_radius + BODY_MARGIN_METERS,
            .formation_clearance = half_width + max_radius + LANE_MARGIN_METERS,
            .terrain_class = terrain_class,
            .displacement_spread = count_spacings(DISPLACEMENT_SPREAD_METERS, control_spacing),
            .displacement_fade_points = DISPLACEMENT_FADE_METERS / control_spacing,
            .bend_stencil_positions = count_spacings(BEND_STENCIL_METERS, position_spacing),
        },
        .phase = SMOOTHING_DISPLACEMENTS,
        .total_length = total_length,
        .turn_radius = full_speed_min_radius + half_width,
        .control_count = control_count,
        .lead_in_control_count = lead_in_control_count,
        .stamp_hash = hash_stamped_cells(),
    };
}


// `run_smoothing()` continues the smoothing job of this thread for about `max_clearance_tests`
// new clearance tests, and returns whether the job finished.
bool run_smoothing(int max_clearance_tests) {
    // Callers may stamp parked units anew between calls, and tests made with other stamped
    // cells would be wrong. A changed stamp hash therefore empties the memo.
    uint32_t stamp_hash = hash_stamped_cells();
    if (stamp_hash != smoothing.stamp_hash) {
        start_clearance_generation();
        smoothing.stamp_hash = stamp_hash;
    }

    // The budget is checked between passes only; the last pass can exceed it.
    int first_test_count = clearance_test_count;
    while (smoothing.phase != SMOOTHING_FINISHED) {
        if (clearance_test_count - first_test_count >= max_clearance_tests)
            return false;
        if (smoothing.phase == SMOOTHING_DISPLACEMENTS)
            run_displacement_iteration();
        else
            run_widening_iteration();
    }
    return true;
}


// `get_clearance_test_count()` returns the clearance tests run on this thread so far.
int get_clearance_test_count(void) {
    return clearance_test_count;
}


// `smooth_route()` smooths the squad route in one call, without a test budget.
void smooth_route(Squad *squad, float max_radius, float half_width, float full_speed_min_radius,
                  int terrain_class) {
    begin_smoothing(squad, max_radius, half_width, full_speed_min_radius, terrain_class);
    run_smoothing(INT_MAX);
}
