#include <stdlib.h>

#include "sim.h"
#include "formation.h"

// Lanes place each formation slot beside the route. At cross sections spaced evenly along the
// route, a linear map turns the slot x (the slot's sideways offset in the formation) into a
// lane x, the sideways offset from the route. The map shifts and squeezes the lanes to keep
// units clear of obstacles beside the route. Positive x points right of the formation
// direction, as returned by `get_right()`.
//
//   slots:      o       o       o           slot x = -4, 0, +4
//                \      |      /            lane x = slot x * scale + offset
//   lanes:   ###| o     o     o  |###       here scale = 0.75, offset = 0
//               |       +        |          lane x = -3, 0, +3
//
//   One cross section seen from behind the squad, with the formation direction into the page.
//   `+` is the route point, at lane x 0, and `###` is an obstacle.

#define LANE_STEP_METERS 2.0f                // cross-section spacing on routes up to 8 km
#define MAX_FULL_LANE_METERS 8000.0f         // longer routes get a wider spacing
#define LANE_MAX_CROSS_SECTIONS 4096         // per squad; 8 km / 2 m = 4000 fit
#define LANE_CLAMP_MARGIN_METERS 0.5f        // least gap from unit edge to obstacle
#define LANE_SLOPE 0.3f                      // largest sideways range change per route meter
#define SAME_LANE_METERS 0.5f                // slots closer in x share a lane
#define NO_GAP_METERS 1e9f                   // gap value while no two lanes are found
#define FREE_WINDOW_METERS 4.0f              // free distances are the minimum within this
#define BELL_REACH_METERS 40.0f              // reach of each offset in the smoothing
#define AVERAGE_WINDOW_METERS 6.0f           // reach of the moving average
#define COLUMN_WINDOW_METERS 8.0f            // reach of the "wide enough" test
#define FOLD_ITERATIONS 3                    // passes over all cross-section pairs
#define FOLD_ATTEMPTS 12                     // shrink steps per pair; 0.8^12 is about 0.07
#define FOLD_SHRINK_FACTOR 0.8f
#define MIN_FORWARD_STEP_FRACTION 0.25f        // of the spacing; least forward lane step

// Cross sections of all squads: a block of `LANE_MAX_CROSS_SECTIONS` per squad, in order of
// `squad_index`.
static LaneCrossSection *lane_cross_sections;

// Route point, formation direction, and its right side at one cross section.
typedef struct {
    V2 point;
    V2 forward;
    V2 right;
} RouteCrossSection;

// The slot x range of a squad, and the smallest scale that keeps its lanes far enough apart.
typedef struct {
    float min_x;
    float max_x;
    float min_scale;
} SlotSpread;


// `get_lane_spacing()` returns the cross-section spacing of the squad route. It grows on
// routes longer than `MAX_FULL_LANE_METERS`; otherwise the cross sections would overflow
// their block.
static float get_lane_spacing(const Squad *squad) {
    float length_scale = fmaxf(1, squad->route_length / MAX_FULL_LANE_METERS);
    return LANE_STEP_METERS * length_scale;
}


// `get_squad_cross_sections()` returns the first cross section in the block of the squad.
static LaneCrossSection *get_squad_cross_sections(const Squad *squad) {
    int first_index = squad->squad_index * LANE_MAX_CROSS_SECTIONS;
    return &lane_cross_sections[first_index];
}


// `formation_allocate_lanes()` allocates the cross sections of all squads once.
void formation_allocate_lanes(void) {
    lane_cross_sections = malloc(sizeof(LaneCrossSection) * MAX_SQUADS * LANE_MAX_CROSS_SECTIONS);
}


// `get_lane_x()` maps a slot x to its lane x at `cross_section`.
static float get_lane_x(const LaneCrossSection *cross_section, float slot_x) {
    return slot_x * cross_section->scale + cross_section->offset;
}


// `interpolate()` returns the value at `fraction` of the way from `here` to `next`.
static float interpolate(float here, float next, float fraction) {
    return here + (next - here) * fraction;
}


// `smooth_lane_offsets()` spreads each lane shift to the cross sections around it, with a
// bell-shaped weight that falls to 0 at `BELL_REACH_METERS`. Lanes then shift gradually ahead
// of and after a narrow spot instead of jumping. Each result is clamped to the range where the
// slots fit.
static void smooth_lane_offsets(LaneCrossSection *raw_cross_sections, int count,
                                const float *min_outer_x, const float *max_outer_x,
                                float min_slot_x, float max_slot_x, float lane_spacing) {
    // The four arrays are static and take 64 KB; in the mod, this code runs on the game's own
    // thread stack. TODO: confirm that they are static to keep them off that stack.
    static float right_offsets[LANE_MAX_CROSS_SECTIONS];
    static float left_offsets[LANE_MAX_CROSS_SECTIONS];
    static float right_middles[LANE_MAX_CROSS_SECTIONS];
    static float left_middles[LANE_MAX_CROSS_SECTIONS];

    // Raised-cosine weights: 1 at the shifted cross section and 0 at the window ends.
    int reach = formation_count_spacings(BELL_REACH_METERS, lane_spacing);
    float bells[2 * reach + 1];
    for (int relative_index = -reach; relative_index <= reach; relative_index++) {
        float angle = PI * (float)relative_index / (float)reach;
        bells[relative_index + reach] = 0.5f * (1 + cosf(angle));
    }

    // Shifts to the right and to the left are tracked apart, as the largest weighted shift
    // each way. Nearby shifts in opposite directions then add up instead of hiding each other.
    for (int cs_index = 0; cs_index < count; cs_index++) {
        float off_r = 0;        // largest weighted offset to the right
        float off_l = 0;        // largest weighted offset to the left (negative)
        float mid_r = 0;        // largest weighted column middle to the right
        float mid_l = 0;        // largest weighted column middle to the left (negative)
        int window_start = cs_index - reach;
        int window_end = cs_index + reach;
        for (int window_index = window_start; window_index <= window_end; window_index++) {
            if (window_index < 0 || window_index >= count)
                continue;
            int relative_index = window_index - cs_index;
            float bell = bells[relative_index + reach];
            const LaneCrossSection *raw = &raw_cross_sections[window_index];
            float offset = raw->offset * bell;
            float middle = raw->middle * bell;
            off_r = fmaxf(off_r, offset);
            off_l = fminf(off_l, offset);
            mid_r = fmaxf(mid_r, middle);
            mid_l = fminf(mid_l, middle);
        }
        right_offsets[cs_index] = off_r;
        left_offsets[cs_index] = off_l;
        right_middles[cs_index] = mid_r;
        left_middles[cs_index] = mid_l;
    }

    // Clamp the results to keep the outermost slots inside the outer range. Where that range
    // is empty, the raw values stay.
    for (int cs_index = 0; cs_index < count; cs_index++) {
        LaneCrossSection *cs = &raw_cross_sections[cs_index];
        float min_x = min_outer_x[cs_index];
        float max_x = max_outer_x[cs_index];
        float min_offset = min_x - min_slot_x * cs->scale;
        float max_offset = max_x - max_slot_x * cs->scale;
        float offset = right_offsets[cs_index] + left_offsets[cs_index];
        float middle = right_middles[cs_index] + left_middles[cs_index];
        if (min_offset <= max_offset)
            cs->offset = clamp_float(offset, min_offset, max_offset);
        if (min_x <= max_x)
            cs->middle = clamp_float(middle, min_x, max_x);
    }
}


// `get_lane_step()` returns how far the lane of `slot_x` moves forward, along the formation
// direction at the first cross section, from one cross section of the pair to the next.
static float get_lane_step(const RouteCrossSection *route_pair,
                           const LaneCrossSection *cross_section_pair, float slot_x) {
    const RouteCrossSection *here = &route_pair[0];
    const RouteCrossSection *next = &route_pair[1];
    float x = get_lane_x(&cross_section_pair[0], slot_x);
    float x_next = get_lane_x(&cross_section_pair[1], slot_x);
    V2 point = add(here->point, mul(here->right, x));
    V2 point_next = add(next->point, mul(next->right, x_next));
    V2 step = sub(point_next, point);
    return dot(step, here->forward);
}


// `unfold_cross_section_pair()` pulls the lanes of two neighboring cross sections toward the
// route until both outer lanes move forward by at least a quarter of the spacing. On the
// inside of a tight bend, a lane far from the route could otherwise move backward ("fold").
static void unfold_cross_section_pair(const RouteCrossSection *route_pair,
                                      LaneCrossSection *cross_section_pair, float min_slot_x,
                                      float max_slot_x, float lane_spacing) {
    float step_min = MIN_FORWARD_STEP_FRACTION * lane_spacing;
    for (int attempt_index = 0; attempt_index < FOLD_ATTEMPTS; attempt_index++) {
        // Smaller forward step of the leftmost and rightmost lanes.
        float step = LARGE_VALUE;
        for (int edge_index = 0; edge_index <= 1; edge_index++) {
            bool is_right_edge = edge_index == 1;
            float slot_x = is_right_edge ? max_slot_x : min_slot_x;
            float edge_step = get_lane_step(route_pair, cross_section_pair, slot_x);
            step = fminf(step, edge_step);
        }
        if (step >= step_min)
            return;

        // Scaling both scale and offset scales every lane x of the pair toward the route.
        for (int pair_index = 0; pair_index <= 1; pair_index++) {
            cross_section_pair[pair_index].scale *= FOLD_SHRINK_FACTOR;
            cross_section_pair[pair_index].offset *= FOLD_SHRINK_FACTOR;
        }
    }
}


// `limit_range_change()` narrows the outer range at `cross_section_index` to the range at
// `neighbor_index`, widened by `max_change` on each side.
static void limit_range_change(float *min_outer_x, float *max_outer_x, int cross_section_index,
                               int neighbor_index, float max_change) {
    float widened_min_x = min_outer_x[neighbor_index] - max_change;
    float widened_max_x = max_outer_x[neighbor_index] + max_change;
    min_outer_x[cross_section_index] = fmaxf(min_outer_x[cross_section_index], widened_min_x);
    max_outer_x[cross_section_index] = fminf(max_outer_x[cross_section_index], widened_max_x);
}


// `measure_slot_spread()` returns the slot x range of the squad and the smallest lane scale.
// That scale squeezes the narrowest gap between two lanes down to two unit radii plus the
// squeezed gap of the faction tuning, and never widens lanes.
static SlotSpread measure_slot_spread(const Squad *squad, float max_radius) {
    // Slots with x values at most `SAME_LANE_METERS` apart stand in one lane, one behind the
    // other, and form no gap.
    int first_index = squad->first_unit_index;
    int end_index = first_index + squad->unit_count;
    float x_min = LARGE_VALUE;
    float x_max = -LARGE_VALUE;
    float gap_min = NO_GAP_METERS;
    for (int unit_index = first_index; unit_index < end_index; unit_index++) {
        float x = sim_units[unit_index].slot_position.x;
        x_min = fminf(x_min, x);
        x_max = fmaxf(x_max, x);
        for (int other_index = unit_index + 1; other_index < end_index; other_index++) {
            float gap = fabsf(x - sim_units[other_index].slot_position.x);
            if (gap > SAME_LANE_METERS)
                gap_min = fminf(gap_min, gap);
        }
    }

    // A squad with a single lane has no gap and keeps a scale of 1.
    float min_scale = 1;
    if (gap_min < NO_GAP_METERS) {
        float gap_meters = formation_get_tuning(squad->unit_type)->squeezed_gap_meters;
        float squeezed = 2 * max_radius + gap_meters;
        min_scale = fminf(1, squeezed / gap_min);
    }
    return (SlotSpread){
        .min_x = x_min,
        .max_x = x_max,
        .min_scale = min_scale,
    };
}

// `get_free_distance_limit()` returns the longest free distance to measure beside the route:
// at least `LANE_MAX_DISTANCE_METERS`, and enough for the outermost slot of a wide formation.
static float get_free_distance_limit(const SlotSpread *spread, float max_radius) {
    float outer_x = fmaxf(-spread->min_x, spread->max_x);
    float needed = outer_x + max_radius + LANE_MARGIN_METERS;
    return fmaxf(LANE_MAX_DISTANCE_METERS, needed);
}


// `sample_route_cross_sections()` fills the route point and directions of each cross section,
// and measures the free distance to its left and right, up to `max_distance`.
static void sample_route_cross_sections(const Squad *squad, int count, float lane_spacing,
                                        float max_distance,
                                        RouteCrossSection *route_cross_sections, float *left_free,
                                        float *right_free) {
    int terrain_class = sim_units[squad->first_unit_index].unit_type->terrain_class;
    for (int cs_index = 0; cs_index < count; cs_index++) {
        RouteCrossSection *route_cs = &route_cross_sections[cs_index];
        V2 unused;
        float d = (float)cs_index * lane_spacing;        // route distance of the cross section
        route_cs->forward = route_get_formation_direction(squad, d);
        route_cs->point = route_get_point(squad, d, &unused);
        route_cs->right = get_right(route_cs->forward);
        V2 point = route_cs->point;
        V2 left = mul(route_cs->right, -1);
        right_free[cs_index] =
            route_measure_free_distance(point, route_cs->right, terrain_class, max_distance);
        left_free[cs_index] =
            route_measure_free_distance(point, left, terrain_class, max_distance);
    }
}


// `find_outer_ranges()` sets the outer range of each cross section: the lane x range where
// the centers of the outermost units stay `LANE_MARGIN_METERS` clear of obstacles. The free
// distances are the smallest within `window` cross sections on each side. A narrow spot then
// also narrows the range just ahead of and after it.
static void find_outer_ranges(int count, int window, float max_radius, float max_distance,
                              const float *left_free, const float *right_free, float *min_outer_x,
                              float *max_outer_x) {
    for (int cs_index = 0; cs_index < count; cs_index++) {
        float left = max_distance;
        float right = max_distance;
        int window_start = cs_index - window;
        int window_end = cs_index + window;
        for (int window_index = window_start; window_index <= window_end; window_index++) {
            if (window_index < 0 || window_index >= count)
                continue;
            left = fminf(left, left_free[window_index]);
            right = fminf(right, right_free[window_index]);
        }
        min_outer_x[cs_index] = -left + max_radius + LANE_MARGIN_METERS;
        max_outer_x[cs_index] = right - max_radius - LANE_MARGIN_METERS;
    }
}


// `limit_range_changes()` narrows the outer ranges until neither edge moves sideways more than
// `LANE_SLOPE` per meter of route. A forward and a backward pass carry each narrowing both
// ahead and behind, and the lanes then shift gradually toward a narrow spot.
static void limit_range_changes(int count, float lane_spacing, float *min_outer_x,
                                float *max_outer_x) {
    // A single cross section has no neighbor to limit its range against.
    if (count < 2)
        return;
    float max_change = LANE_SLOPE * lane_spacing;
    for (int cs_index = 1; cs_index < count; cs_index++) {
        int before_index = cs_index - 1;
        limit_range_change(min_outer_x, max_outer_x, cs_index, before_index, max_change);
    }
    for (int cs_index = count - 2; cs_index >= 0; cs_index--) {
        int after_index = cs_index + 1;
        limit_range_change(min_outer_x, max_outer_x, cs_index, after_index, max_change);
    }
}


// `get_lane_squeeze()` returns the lane scale that fits a slot x range `span` wide into an
// outer range `width` wide. Values of 1 or more mean the slots fit unsqueezed; an empty range
// (negative `width`) gives 0, and a single-lane formation (no `span`) gives 1.
static float get_lane_squeeze(float span, float width) {
    if (span > 0)
        return fmaxf(0, width) / span;
    return 1;
}


// `fit_raw_cross_sections()` fits the lane map of each cross section to its outer range alone,
// before any smoothing. The column middle is the range center, or the middle of the free
// passage when no unit fits.
static void fit_raw_cross_sections(int count, const SlotSpread *spread, const float *min_outer_x,
                                   const float *max_outer_x, const float *left_free,
                                   const float *right_free, LaneCrossSection *raw_cross_sections) {
    float center = (spread->min_x + spread->max_x) / 2;
    float span = spread->max_x - spread->min_x;
    for (int cs_index = 0; cs_index < count; cs_index++) {
        float min_x = min_outer_x[cs_index];
        float max_x = max_outer_x[cs_index];
        float width = max_x - min_x;
        LaneCrossSection *cs = &raw_cross_sections[cs_index];
        if (min_x <= max_x) {
            cs->middle = (min_x + max_x) / 2;
        } else {
            float right = right_free[cs_index];
            float left = left_free[cs_index];
            cs->middle = (right - left) / 2;
        }

        // A formation that fits keeps its width and takes the offset nearest 0 that keeps all
        // slots in range. This offset is 0 itself when the slots already fit.
        if (span <= width) {
            float lowest = min_x - spread->min_x;
            float highest = max_x - spread->max_x;
            float left_offset = fminf(0, highest);
            cs->scale = 1;
            cs->offset = fmaxf(lowest, left_offset);
            cs->is_wide_enough = true;
        } else {
            // Otherwise it is squeezed to the range width around the middle, but not below
            // `min_scale`; then it no longer counts as wide enough.
            float squeeze = get_lane_squeeze(span, width);
            cs->is_wide_enough = squeeze >= spread->min_scale;
            cs->scale = fmaxf(squeeze, spread->min_scale);
            cs->offset = cs->middle - center * cs->scale;
        }
    }
}


// `average_cross_sections()` stores the final cross sections of the squad. Scale, offset, and
// middle are averages over `average_window` cross sections on each side. A cross section is
// wide enough only if every raw one within the wider `column_window` is.
static void average_cross_sections(const LaneCrossSection *raw_cross_sections, int count,
                                   int average_window, int column_window, float max_radius,
                                   const float *left_free, const float *right_free,
                                   LaneCrossSection *squad_cross_sections) {
    for (int cs_index = 0; cs_index < count; cs_index++) {
        float scale_sum = 0;
        float offset_sum = 0;
        float middle_sum = 0;
        int n = 0;        // number of averaged cross sections, at least 1 (this one)
        bool is_wide_enough = true;
        int window_start = cs_index - column_window;
        int window_end = cs_index + column_window;
        for (int window_index = window_start; window_index <= window_end; window_index++) {
            if (window_index < 0 || window_index >= count)
                continue;
            const LaneCrossSection *raw = &raw_cross_sections[window_index];
            is_wide_enough &= raw->is_wide_enough;
            int relative_index = window_index - cs_index;
            bool is_in_average = abs(relative_index) <= average_window;
            if (!is_in_average)
                continue;
            scale_sum += raw->scale;
            offset_sum += raw->offset;
            middle_sum += raw->middle;
            n++;
        }

        // The clamp range for units comes from the free distances at this cross section alone,
        // with the smaller `LANE_CLAMP_MARGIN_METERS`.
        float min_x = -left_free[cs_index] + max_radius + LANE_CLAMP_MARGIN_METERS;
        float max_x = right_free[cs_index] - max_radius - LANE_CLAMP_MARGIN_METERS;
        squad_cross_sections[cs_index] = (LaneCrossSection){
            .scale = scale_sum / (float)n,
            .offset = offset_sum / (float)n,
            .middle = middle_sum / (float)n,
            .min_x = min_x,
            .max_x = max_x,
            .is_wide_enough = is_wide_enough,
        };
    }
}


// `unfold_lanes()` unfolds every pair of neighboring cross sections. Each pair shares a cross
// section with the pair before it. A shrink can fold that earlier pair again after its turn;
// the passes repeat `FOLD_ITERATIONS` times.
static void unfold_lanes(const RouteCrossSection *route_cross_sections,
                         LaneCrossSection *squad_cross_sections, int count,
                         const SlotSpread *spread, float lane_spacing) {
    for (int iteration_index = 0; iteration_index < FOLD_ITERATIONS; iteration_index++) {
        for (int cs_index = 0; cs_index + 1 < count; cs_index++) {
            const RouteCrossSection *route_pair = &route_cross_sections[cs_index];
            LaneCrossSection *cs_pair = &squad_cross_sections[cs_index];
            unfold_cross_section_pair(route_pair, cs_pair, spread->min_x, spread->max_x,
                                      lane_spacing);
        }
    }
}


// `formation_set_up_lanes()` computes the cross sections of the squad route: it measures the free
// space beside the route, fits the lane map at each cross section, then smooths, averages, and
// unfolds the lanes along the route.
void formation_set_up_lanes(Squad *squad, float max_radius) {
    // The count covers the whole route plus one cross section at or past its end. With the
    // spacing of `get_lane_spacing()`, it stays below `LANE_MAX_CROSS_SECTIONS`.
    SlotSpread spread = measure_slot_spread(squad, max_radius);
    float spacing = get_lane_spacing(squad);
    int free_window = formation_count_spacings(FREE_WINDOW_METERS, spacing);
    int average_window = formation_count_spacings(AVERAGE_WINDOW_METERS, spacing);
    int column_window = formation_count_spacings(COLUMN_WINDOW_METERS, spacing);
    int count = (int)(squad->route_length / spacing) + 2;
    squad->cross_section_count = count;

    // Free space and outer ranges.
    RouteCrossSection route_cross_sections[LANE_MAX_CROSS_SECTIONS];
    float left_free[LANE_MAX_CROSS_SECTIONS];
    float right_free[LANE_MAX_CROSS_SECTIONS];
    float min_outer_x[LANE_MAX_CROSS_SECTIONS];
    float max_outer_x[LANE_MAX_CROSS_SECTIONS];
    float d_max = get_free_distance_limit(&spread, max_radius);        // free distance limit
    sample_route_cross_sections(squad, count, spacing, d_max, route_cross_sections, left_free,
                                right_free);
    find_outer_ranges(count, free_window, max_radius, d_max, left_free, right_free, min_outer_x,
                      max_outer_x);
    limit_range_changes(count, spacing, min_outer_x, max_outer_x);

    // Lane maps; the smoothing runs only with the `switches_is_smooth_route_on` switch.
    LaneCrossSection raw_cross_sections[LANE_MAX_CROSS_SECTIONS];
    fit_raw_cross_sections(count, &spread, min_outer_x, max_outer_x, left_free, right_free,
                           raw_cross_sections);
    if (switches_is_smooth_route_on)
        smooth_lane_offsets(raw_cross_sections, count, min_outer_x, max_outer_x, spread.min_x,
                            spread.max_x, spacing);
    LaneCrossSection *squad_cross_sections = get_squad_cross_sections(squad);
    average_cross_sections(raw_cross_sections, count, average_window, column_window, max_radius,
                           left_free, right_free, squad_cross_sections);
    unfold_lanes(route_cross_sections, squad_cross_sections, count, &spread, spacing);
}


// `formation_get_lane_cross_section()` returns the cross section at `distance` along the route,
// interpolated between its two neighbors. Distances outside the route use the first or last
// cross section.
LaneCrossSection formation_get_lane_cross_section(const Squad *squad, float distance) {
    const LaneCrossSection *cross_sections = get_squad_cross_sections(squad);
    int count = squad->cross_section_count;
    float last = (float)(count - 1);
    float below_last = fminf(last, distance / get_lane_spacing(squad));
    float fractional_index = fmaxf(0, below_last);
    int cs_index = (int)fractional_index;
    int next_index = cs_index + 1;
    if (next_index >= count)
        next_index = cs_index;
    float fraction = fractional_index - (float)cs_index;

    // A yes/no value cannot be interpolated; it comes from the nearer cross section.
    const LaneCrossSection *here = &cross_sections[cs_index];
    const LaneCrossSection *next = &cross_sections[next_index];
    int nearer_index = fraction < 0.5f ? cs_index : next_index;
    return (LaneCrossSection){
        .scale = interpolate(here->scale, next->scale, fraction),
        .offset = interpolate(here->offset, next->offset, fraction),
        .middle = interpolate(here->middle, next->middle, fraction),
        .min_x = interpolate(here->min_x, next->min_x, fraction),
        .max_x = interpolate(here->max_x, next->max_x, fraction),
        .is_wide_enough = cross_sections[nearer_index].is_wide_enough,
    };
}


// `formation_do_lanes_fit()` tests whether the formation is wide enough at every cross-section
// spacing from `from_distance` to `to_distance` along the route.
bool formation_do_lanes_fit(const Squad *squad, float from_distance, float to_distance) {
    float spacing = get_lane_spacing(squad);
    int last_step_index = (int)floorf((to_distance - from_distance) / spacing);
    for (int step_index = 0; step_index <= last_step_index; step_index++) {
        float d = from_distance + (float)step_index * spacing;        // route distance
        LaneCrossSection cs = formation_get_lane_cross_section(squad, d);
        if (!cs.is_wide_enough)
            return false;
    }
    return true;
}


// `formation_is_wide_enough()` runs the "wide enough" test of `fit_raw_cross_sections()` at a
// single cross section through `point`: the outer range there must hold the slot x range,
// squeezed by no less than `min_scale`. A pass route fails where the squad would need a column.
//
//   ###|<---- left_free ---->+<---- right_free ---->|###
//      |<- r + m ->|                    |<- r + m ->|
//                min_x                max_x
//                  |<--- outer range -->|
//
//   Cross section seen from behind the squad, with `forward` into the page. `+` is `point`,
//   `###` an obstacle, `r` the largest unit radius, and `m` is `LANE_MARGIN_METERS`. The
//   outer range holds the centers of the outermost units.
//
bool formation_is_wide_enough(const Squad *squad, V2 point, V2 forward) {
    // The largest unit radius is measured here; `formation_set_up_lanes()` gets it from its
    // caller.
    float max_radius = 0;
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++)
        max_radius = fmaxf(max_radius, sim_units[unit_index].unit_type->radius);
    SlotSpread spread = measure_slot_spread(squad, max_radius);
    float max_distance = get_free_distance_limit(&spread, max_radius);
    int terrain_class = sim_units[squad->first_unit_index].unit_type->terrain_class;

    // Outer range as in `find_outer_ranges()`, but from this point alone. Unlike
    // `formation_set_up_lanes()`, it takes no minimum over `FREE_WINDOW_METERS`, and neither the
    // `LANE_SLOPE` limit nor the `COLUMN_WINDOW_METERS` window applies.
    V2 right = get_right(forward);
    V2 left = mul(right, -1);
    float right_free = route_measure_free_distance(point, right, terrain_class, max_distance);
    float left_free = route_measure_free_distance(point, left, terrain_class, max_distance);
    float min_x = -left_free + max_radius + LANE_MARGIN_METERS;
    float max_x = right_free - max_radius - LANE_MARGIN_METERS;
    float span = spread.max_x - spread.min_x;
    return get_lane_squeeze(span, max_x - min_x) >= spread.min_scale;
}


// `formation_get_lane_point()` returns the map point of the `unit` lane at `distance` along the
// route. A squad in column follows the column middle instead of its slot lane. With the
// `switches_is_smooth_driving_on` switch off, every unit follows the route itself.
V2 formation_get_lane_point(const Squad *squad, const Unit *unit, float distance) {
    V2 unused;
    V2 route_point = route_get_extended_point(squad, distance, &unused);
    if (!switches_is_smooth_driving_on)
        return route_point;

    LaneCrossSection cs = formation_get_lane_cross_section(squad, distance);
    float x;
    if (squad->is_in_column)
        x = cs.middle;
    else
        x = get_lane_x(&cs, unit->slot_position.x);

    // Where the clamp range is empty, the unit takes its middle. This point is equally far
    // from the obstacles on both sides.
    if (cs.min_x > cs.max_x)
        x = (cs.min_x + cs.max_x) / 2;
    else
        x = clamp_float(x, cs.min_x, cs.max_x);

    V2 forward = route_get_formation_direction(squad, distance);
    V2 right = get_right(forward);
    return add(route_point, mul(right, x));
}
