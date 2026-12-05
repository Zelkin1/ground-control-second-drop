#include "sim.h"

// Stamping marks the cells around parked units as cliffs in the game grid. Path searches and
// route set-up then treat parked squads as obstacles. Each stamp is logged and undone by
// `coordination_unstamp_parked()`. This file also moves parking positions off parked squads.

#define MAX_STAMPED_CELLS 4096                 // further cells stay unstamped
#define PARKED_STAMP_MARGIN_METERS 1.0f        // added to the radius of each stamped disc
#define FREE_PARKING_MAX_RINGS 12
#define FREE_PARKING_RING_POINTS 6        // candidates on the first ring; ring n has 6n
#define NO_PARKED_UNIT (-1)
#define NO_PARKED_AREA (-1)
#define WHOLE_PARKING_RING_METERS 2.0f        // ring spacing for whole-formation shifts
#define WHOLE_PARKING_MAX_RINGS 25            // shifts reach up to 50 m

// Undo log of the stamps on this thread: the index and old value of each stamped cell.
static _Thread_local int stamped_cell_indices[MAX_STAMPED_CELLS];
static _Thread_local int stamped_values[MAX_STAMPED_CELLS];
static _Thread_local int stamped_count;
static _Thread_local int nested_stamp_count;

// Bounding box of the stamped cells. The clearance field does not know about stamps;
// `coordination_get_stamp_distance_cells()` lets it stay below the distance to this box.
static _Thread_local StampBox stamp_box;

// Set while `coordination_stamp_parked_for_search()` runs; it selects the search radii of
// move-ahead stamps.
static _Thread_local bool is_search_stamping;


// `get_truncated_cell_coordinate()` converts a map coordinate to a cell coordinate by
// truncation toward 0, like `gc_get_cell_and_coordinates_at()`. `sim_get_cell_coordinate()`
// rounds down instead. The two differ only for negative coordinates.
static int get_truncated_cell_coordinate(float meters) {
    return (int)(meters / GC_CELL_METERS);
}


// `get_cell_index()` returns the grid cell index that holds `point`.
static int get_cell_index(V2 point) {
    int cell_x = get_truncated_cell_coordinate(point.x);
    int cell_y = get_truncated_cell_coordinate(point.y);
    return sim_make_cell_index(cell_x, cell_y);
}


// `grow_stamp_box()` grows the stamp box to hold the given cell.
static void grow_stamp_box(int cell_x, int cell_y) {
    if (!stamp_box.has_cells) {
        stamp_box = (StampBox){
            .has_cells = true,
            .min_x = cell_x,
            .min_y = cell_y,
            .max_x = cell_x,
            .max_y = cell_y,
        };
        return;
    }
    if (cell_x < stamp_box.min_x)
        stamp_box.min_x = cell_x;
    if (cell_x > stamp_box.max_x)
        stamp_box.max_x = cell_x;
    if (cell_y < stamp_box.min_y)
        stamp_box.min_y = cell_y;
    if (cell_y > stamp_box.max_y)
        stamp_box.max_y = cell_y;
}


// `get_box_axis_distance()` returns how many cells `value` lies outside the range from
// `min_value` to `max_value`, or 0 inside it.
static int get_box_axis_distance(int value, int min_value, int max_value) {
    if (value < min_value)
        return min_value - value;
    if (value > max_value)
        return value - max_value;
    return 0;
}


// `coordination_get_stamp_distance_cells()` returns the distance in cells from a cell to the stamp
// box, as the larger of the two axis distances. No stamped cell is closer than that.
int coordination_get_stamp_distance_cells(int cell_x, int cell_y) {
    if (!stamp_box.has_cells)
        return NO_STAMP_DISTANCE_CELLS;
    int dx = get_box_axis_distance(cell_x, stamp_box.min_x, stamp_box.max_x);        // cells
    int dy = get_box_axis_distance(cell_y, stamp_box.min_y, stamp_box.max_y);        // cells
    return dx > dy ? dx : dy;
}


// `coordination_get_stamp_box()` returns the stamp box of this thread. With
// `coordination_set_stamp_box()`, a worker thread can use the box of stamps made on another
// thread.
StampBox coordination_get_stamp_box(void) {
    return stamp_box;
}


// `coordination_set_stamp_box()` replaces the stamp box of this thread.
void coordination_set_stamp_box(StampBox box) {
    stamp_box = box;
}


// `stamp_cell()` turns a cell into a cliff and logs its old value. It skips cells that are
// already cliffs, and the start and end cells of the path search; otherwise the search could
// start or end in a blocked cell.
static void stamp_cell(int cell_x, int cell_y, int start_cell_index, int end_cell_index) {
    int cell_index = sim_make_cell_index(cell_x, cell_y);
    int cell_value = gc_get_cell(cell_x, cell_y);
    bool is_search_end = cell_index == start_cell_index || cell_index == end_cell_index;
    bool is_kept = is_search_end || cell_value == GC_CELL_CLIFF;

    // A full log leaves further cells unstamped; they could not be restored.
    if (is_kept || stamped_count >= MAX_STAMPED_CELLS)
        return;
    stamped_cell_indices[stamped_count] = cell_index;
    stamped_values[stamped_count] = cell_value;
    grow_stamp_box(cell_x, cell_y);
    stamped_count++;
    gc_set_cell(cell_x, cell_y, GC_CELL_CLIFF);
}


// `stamp_parking_disc()` stamps every cell that overlaps the disc around `center`, or with
// `is_center_test`, only the cells with their center inside the disc.
//
//   Stamped cells (x) around the disc center (o):
//
//   overlap test     center test
//    . x x x .        . . x . .
//    x x x x x        . x x x .
//    x x o x x        x x o x x
//    x x x x x        . x x x .
//    . x x x .        . . x . .
//
static void stamp_parking_disc(V2 center, float radius, bool is_center_test, int start_cell_index,
                               int end_cell_index) {
    int min_cell_y = get_truncated_cell_coordinate(center.y - radius);
    int max_cell_y = get_truncated_cell_coordinate(center.y + radius);
    int min_cell_x = get_truncated_cell_coordinate(center.x - radius);
    int max_cell_x = get_truncated_cell_coordinate(center.x + radius);
    for (int cell_y = min_cell_y; cell_y <= max_cell_y; cell_y++) {
        for (int cell_x = min_cell_x; cell_x <= max_cell_x; cell_x++) {
            V2 tested = sim_get_closest_cell_point(cell_x, cell_y, center);
            if (is_center_test)
                tested = sim_get_cell_center(cell_x, cell_y);
            if (length_squared(sub(tested, center)) < radius * radius)
                stamp_cell(cell_x, cell_y, start_cell_index, end_cell_index);
        }
    }
}


// `get_closest_hull_point()` returns the point of the convex `hull` closest to `point`, or
// `point` itself when it lies inside. The inside test needs the corners in counterclockwise
// order, as `coordination_find_stopped_hull()` returns them.
static V2 get_closest_hull_point(V2 point, const V2 *hull, int count) {
    // A hull with fewer than three corners is a point or a segment and has no inside.
    bool is_inside = count >= 3;
    V2 closest = hull[0];
    float closest_distance_squared = length_squared(sub(point, closest));
    for (int corner_index = 0; corner_index < count; corner_index++) {
        V2 a = hull[corner_index];                      // edge start
        V2 b = hull[(corner_index + 1) % count];        // edge end

        // A point to the right of any edge lies outside.
        if (det2(sub(b, a), sub(point, a)) < 0)
            is_inside = false;
        V2 on_edge = coordination_get_closest_segment_point(point, a, b);
        float edge_distance_squared = length_squared(sub(point, on_edge));
        if (edge_distance_squared < closest_distance_squared) {
            closest = on_edge;
            closest_distance_squared = edge_distance_squared;
        }
    }
    return is_inside ? point : closest;
}


// `get_hull_distance()` returns the distance from `point` to the convex `hull`, 0 inside it.
static float get_hull_distance(V2 point, const V2 *hull, int count) {
    V2 closest = get_closest_hull_point(point, hull, count);
    return len(sub(point, closest));
}


// `is_stamped_member()` tests whether a squad member counts as parked: stopped and not riding
// in a carrier.
static bool is_stamped_member(const Unit *member) {
    return member->is_stopped && !member->is_carried;
}


// `coordination_find_stopped_hull()` fills `hull` with the convex hull of the parked members'
// positions, in counterclockwise order, and returns its corner count. It also returns the largest
// member radius. The hull comes from gift wrapping, starting at the leftmost position.
int coordination_find_stopped_hull(const Squad *parked, V2 *hull, float *max_radius) {
    V2 points[MAX_MEMBERS];
    int point_count = 0;
    int start_index = 0;
    *max_radius = 0;
    int end_index = parked->first_unit_index + parked->unit_count;
    for (int unit_index = parked->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *member = &sim_units[unit_index];
        if (!is_stamped_member(member) || point_count == MAX_MEMBERS)
            continue;
        points[point_count] = member->position;
        if (member->position.x < points[start_index].x)
            start_index = point_count;
        *max_radius = fmaxf(*max_radius, member->unit_type->radius);
        point_count++;
    }
    if (point_count == 0)
        return 0;

    // Each step takes as the next corner the position that leaves all others on the left of
    // the new edge; of collinear positions, the farthest. The count limit is a safeguard.
    int count = 0;
    int current_index = start_index;
    do {
        hull[count] = points[current_index];
        count++;
        int next_index = (current_index + 1) % point_count;
        for (int candidate_index = 0; candidate_index < point_count; candidate_index++) {
            V2 to_next = sub(points[next_index], points[current_index]);
            V2 to_candidate = sub(points[candidate_index], points[current_index]);
            float side = det2(to_next, to_candidate);
            bool is_farther = length_squared(to_candidate) > length_squared(to_next);
            if (side < 0 || (side == 0 && is_farther))
                next_index = candidate_index;
        }
        current_index = next_index;
    } while (current_index != start_index && count < point_count);
    return count;
}


// `stamp_parked_disc()` stamps the disc around a parked body of `body_radius`, grown by the
// stamp margin. With `--smoothroute`, an infantry squad gets a margin of one infantry width and
// the cell center test instead. Its route then keeps one infantry width from parked bodies, and
// no more.
static void stamp_parked_disc(const Squad *moving_squad, V2 center, float body_radius,
                              int start_cell_index, int end_cell_index) {
    bool is_tight = switches_is_smooth_route_on && sim_is_infantry_type(moving_squad->unit_type);
    float margin = PARKED_STAMP_MARGIN_METERS;
    if (is_tight)
        margin = 2 * moving_squad->unit_type->radius;
    stamp_parking_disc(center, body_radius + margin, is_tight, start_cell_index, end_cell_index);
}


// `stamp_unit()` stamps a disc around one parked unit.
static void stamp_unit(const Unit *parked, const Squad *moving_squad, int start_cell_index,
                       int end_cell_index) {
    stamp_parked_disc(moving_squad, parked->position, parked->unit_type->radius, start_cell_index,
                      end_cell_index);
}


// `stamp_squad_parking_disc()` stamps one disc that covers a whole squad, centered on the mean
// member point. The member points are the parking positions when `is_at_parking_positions`
// is set, and the current positions otherwise.
static void stamp_squad_parking_disc(const Squad *parked, bool is_at_parking_positions,
                                     const Squad *moving_squad, int start_cell_index,
                                     int end_cell_index) {
    V2 sum = v2(0, 0);
    int end_index = parked->first_unit_index + parked->unit_count;
    for (int unit_index = parked->first_unit_index; unit_index < end_index; unit_index++) {
        V2 member_point = sim_get_member_point(&sim_units[unit_index], is_at_parking_positions);
        sum = add(sum, member_point);
    }
    V2 center = mul(sum, 1.0f / (float)parked->unit_count);

    // The radius reaches the outer edge of the farthest member.
    float max_edge_distance = 0;
    for (int unit_index = parked->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *member = &sim_units[unit_index];
        V2 member_point = sim_get_member_point(member, is_at_parking_positions);
        float edge_distance = len(sub(member_point, center)) + member->unit_type->radius;
        max_edge_distance = fmaxf(max_edge_distance, edge_distance);
    }
    stamp_parked_disc(moving_squad, center, max_edge_distance, start_cell_index, end_cell_index);
}


// `stamp_rerouting_obstacles()` stamps the obstacles of a rerouting squad: one disc per
// coordinated squad, and the move-ahead discs of a move-ahead reroute.
static void stamp_rerouting_obstacles(const Squad *moving_squad, int start_cell_index,
                                      int end_cell_index) {
    // A parked or settled squad gets its disc at the current positions. When the moving squad
    // avoids the parking of a squad, that squad gets its disc at the parking positions.
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        const Squad *other_squad = &sim_squads[squad_index];
        bool is_coordinated_other =
            other_squad != moving_squad && sim_are_squads_coordinated(moving_squad, other_squad);
        bool is_parked_squad = !sim_is_squad_busy(other_squad) || other_squad->is_settled;
        bool is_parking_ahead = moving_squad->is_avoiding_parking[squad_index];
        if (is_coordinated_other && is_parked_squad)
            stamp_squad_parking_disc(other_squad, false, moving_squad, start_cell_index,
                                     end_cell_index);
        else if (is_coordinated_other && is_parking_ahead)
            stamp_squad_parking_disc(other_squad, true, moving_squad, start_cell_index,
                                     end_cell_index);
    }

    // A move-ahead reroute adds its own discs, with separate radii for the path search and
    // the route set-up.
    if (!moving_squad->is_move_ahead_reroute)
        return;
    for (int disc_index = 0; disc_index < moving_squad->move_ahead_stamp_count; disc_index++) {
        V2 center = moving_squad->move_ahead_stamp_centers[disc_index];
        float radius = moving_squad->move_ahead_set_up_stamp_radii[disc_index];
        if (is_search_stamping)
            radius = moving_squad->move_ahead_stamp_radii[disc_index];
        stamp_parking_disc(center, radius, false, start_cell_index, end_cell_index);
    }
}


static bool is_boarded_carrier(const Squad *moving_squad, int carrier_index) {
    if (!switches_is_formation_boarding_on)
        return false;
    int end_index = moving_squad->first_unit_index + moving_squad->unit_count;
    for (int unit_index = moving_squad->first_unit_index; unit_index < end_index; unit_index++) {
        if (sim_is_boarding(&sim_units[unit_index], carrier_index))
            return true;
    }
    return false;
}


// `stamp_parked_units()` stamps a disc around each parked unit of the other idle squads. Units
// in a carrier stay unstamped, as do squads that board the moving squad (`--squadscoordination`)
// and the infantry that the moving vehicles can run over (`--crush`).
static void stamp_parked_units(const Squad *moving_squad, int start_cell_index,
                               int end_cell_index) {
    for (int other_index = 0; other_index < sim_unit_count; other_index++) {
        const Unit *other = &sim_units[other_index];
        const Squad *other_squad = &sim_squads[other->squad_index];
        bool is_other_unit = other_squad != moving_squad && !other->is_carried;
        bool is_boarding_squad = sim_is_squad_boarding(other_squad, moving_squad);
        bool is_ignored_boarder = switches_is_squad_coordination_on && is_boarding_squad;
        bool is_ignored_carrier = is_boarded_carrier(moving_squad, other_index);
        bool is_stamped_other = is_other_unit && !is_ignored_boarder && !is_ignored_carrier;
        bool is_parked = other->is_stopped && !sim_is_squad_busy(other_squad);
        if (is_stamped_other && is_parked && !sim_can_squad_crush(moving_squad, other))
            stamp_unit(other, moving_squad, start_cell_index, end_cell_index);
    }
}


// `coordination_stamp_parked()` stamps the obstacles that the path of `moving_squad` from `start`
// to `end` must avoid: those of `stamp_rerouting_obstacles()` for a rerouting squad, and those of
// `stamp_parked_units()` otherwise. In `AVOID_ORIGINAL` mode, nothing is stamped.
void coordination_stamp_parked(const Squad *moving_squad, V2 start, V2 end) {
    // Any earlier stamps are forgotten here, not undone; callers undo them first with
    // `coordination_unstamp_parked()`. TODO: confirm.
    if (stamped_count > 0)
        nested_stamp_count++;
    stamped_count = 0;
    stamp_box.has_cells = false;
    if (sim_avoid_mode == AVOID_ORIGINAL)
        return;
    int start_cell_index = get_cell_index(start);
    int end_cell_index = get_cell_index(end);
    if (moving_squad->is_rerouting)
        stamp_rerouting_obstacles(moving_squad, start_cell_index, end_cell_index);
    else
        stamp_parked_units(moving_squad, start_cell_index, end_cell_index);
}


// `find_parked_overlap()` returns the index of the first parked unit of another squad that the
// circle around `point` overlaps, with the stamp margin, or `NO_PARKED_UNIT`. With `--crush`, it
// skips the infantry that the vehicles of `moving_squad` can run over.
static int find_parked_overlap(const Squad *moving_squad, V2 point, float radius) {
    for (int other_index = 0; other_index < sim_unit_count; other_index++) {
        const Unit *other = &sim_units[other_index];
        const Squad *other_squad = &sim_squads[other->squad_index];
        bool is_other_squad = other_squad != moving_squad && !other->is_carried;
        bool is_parked = other->is_stopped && !sim_is_squad_busy(other_squad);
        if (!is_other_squad || !is_parked || sim_can_squad_crush(moving_squad, other))
            continue;
        if (is_boarded_carrier(moving_squad, other_index))
            continue;
        float gap = other->unit_type->radius + radius + PARKED_STAMP_MARGIN_METERS;
        if (length_squared(sub(other->position, point)) < gap * gap)
            return other_index;
    }
    return NO_PARKED_UNIT;
}


// `is_free_parking_spot()` tests whether `point` can take parking position `parking_index`:
// away from the other parking positions of the squad, off parked units, and on clear terrain.
static bool is_free_parking_spot(const Squad *squad, const float *parking_positions,
                                 int parking_index, V2 point, float radius, int terrain_class) {
    for (int other_index = 0; other_index < squad->unit_count; other_index++) {
        // Two circles of `radius` overlap closer than 2 * `radius`, and its square is 4 r^2.
        V2 other = sim_get_pair_point(parking_positions, other_index);
        bool is_too_close = length_squared(sub(other, point)) < 4 * radius * radius;
        if (other_index != parking_index && is_too_close)
            return false;
    }
    if (find_parked_overlap(squad, point, radius) != NO_PARKED_UNIT)
        return false;
    return maps_is_circle_clear(point, radius, terrain_class);
}


// `get_ring_offset()` returns candidate `point_index` on ring `ring_index`. The ring radius is
// `ring_index` times `spacing`. Candidates start at `away_angle` and then alternate between
// both sides of it, one angle step farther each time.
//
//   Order of the 6 candidates on the first ring, in map view with `away` pointing east.
//   Candidate 0 lies on `away`; odd indexes turn counterclockwise from it, and the other even
//   indexes clockwise:
//
//          3       1
//
//      5       o       0  ---> away
//
//          4       2
//
static V2 get_ring_offset(float away_angle, int ring_index, int point_index, int point_count,
                          float spacing) {
    float step = 2 * PI / (float)point_count;
    int side_steps = (point_index + 1) / 2;
    float side = point_index % 2 == 1 ? 1.0f : -1.0f;
    float a = away_angle + side * (float)side_steps * step;        // candidate angle
    V2 direction = v2(cosf(a), sinf(a));
    return mul(direction, (float)ring_index * spacing);
}


// `find_free_parking_spot()` searches rings around `position`, nearest first and starting in
// the `away` direction, for a free spot for parking position `parking_index`. The ring
// spacing is the unit radius.
static bool find_free_parking_spot(const Squad *squad, const float *parking_positions,
                                   int parking_index, V2 position, V2 away, float radius,
                                   int terrain_class, V2 *spot) {
    float away_angle = atan2f(away.y, away.x);
    for (int ring_index = 1; ring_index <= FREE_PARKING_MAX_RINGS; ring_index++) {
        int point_count = FREE_PARKING_RING_POINTS * ring_index;
        for (int point_index = 0; point_index < point_count; point_index++) {
            V2 offset = get_ring_offset(away_angle, ring_index, point_index, point_count, radius);
            V2 candidate = add(position, offset);
            if (is_free_parking_spot(squad, parking_positions, parking_index, candidate, radius,
                                     terrain_class)) {
                *spot = candidate;
                return true;
            }
        }
    }
    return false;
}


// `coordination_free_parking_positions()` moves each parking position that overlaps a parked unit
// to the nearest free spot, preferring the side away from that unit. Positions without a free spot
// stay. All members are taken to have the radius and terrain class of the first one.
void coordination_free_parking_positions(const Squad *squad, float *parking_positions) {
    const Unit *first = &sim_units[squad->first_unit_index];
    float radius = first->unit_type->radius;
    int terrain_class = first->unit_type->terrain_class;
    for (int parking_index = 0; parking_index < squad->unit_count; parking_index++) {
        V2 position = sim_get_pair_point(parking_positions, parking_index);
        int parked_index = find_parked_overlap(squad, position, radius);
        if (parked_index == NO_PARKED_UNIT)
            continue;
        V2 from_parked = sub(position, sim_units[parked_index].position);
        V2 away = get_direction(from_parked, 0, v2(1, 0));
        V2 spot;
        if (!find_free_parking_spot(squad, parking_positions, parking_index, position, away,
                                    radius, terrain_class, &spot))
            continue;
        sim_set_pair_point(parking_positions, parking_index, spot);
    }
}


// The area of a parked squad: the hull of its parked members, grown by `reach` (the largest
// member radius plus the stamp margin).
typedef struct {
    V2 hull[MAX_MEMBERS];
    int corner_count;
    float reach;
} ParkedArea;

typedef struct {
    ParkedArea areas[MAX_SQUADS];
    int count;
} ParkedAreas;


// `find_parked_areas()` collects the areas of all idle squads other than `squad` that have
// parked members. With `--crush`, it skips the infantry squads that the vehicles of `squad` can
// run over.
static void find_parked_areas(const Squad *squad, ParkedAreas *parked) {
    parked->count = 0;
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        const Squad *other_squad = &sim_squads[squad_index];
        if (other_squad == squad || sim_is_squad_busy(other_squad))
            continue;
        // The first member stands for the whole squad, as it does for the moving squad in
        // `sim_can_squad_crush()`. TODO: confirm that no squad mixes infantry and vehicles.
        bool has_members = other_squad->unit_count > 0;
        const Unit *first_member = &sim_units[other_squad->first_unit_index];
        if (has_members && sim_can_squad_crush(squad, first_member))
            continue;
        if (switches_is_formation_boarding_on && sim_is_squad_boarding(squad, other_squad))
            continue;
        ParkedArea *area = &parked->areas[parked->count];
        float max_radius;
        area->corner_count = coordination_find_stopped_hull(other_squad, area->hull, &max_radius);
        area->reach = max_radius + PARKED_STAMP_MARGIN_METERS;
        if (area->corner_count > 0)
            parked->count++;
    }
}


// `find_overlapped_area()` returns the index of the first parked area that the circle around
// `point` overlaps, or `NO_PARKED_AREA`.
static int find_overlapped_area(const ParkedAreas *parked, V2 point, float radius) {
    for (int area_index = 0; area_index < parked->count; area_index++) {
        const ParkedArea *area = &parked->areas[area_index];
        float distance = get_hull_distance(point, area->hull, area->corner_count);
        if (distance < area->reach + radius)
            return area_index;
    }
    return NO_PARKED_AREA;
}


// `get_area_center()` returns the mean of the hull corners of `area`.
static V2 get_area_center(const ParkedArea *area) {
    V2 sum = v2(0, 0);
    for (int corner_index = 0; corner_index < area->corner_count; corner_index++)
        sum = add(sum, area->hull[corner_index]);
    return mul(sum, 1.0f / (float)area->corner_count);
}


// `is_formation_spot_free()` tests whether all parking positions, shifted by `offset`, are off
// the parked areas and on clear terrain.
static bool is_formation_spot_free(const Squad *squad, const float *parking_positions, V2 offset,
                                   const ParkedAreas *parked) {
    const Unit *first = &sim_units[squad->first_unit_index];
    float radius = first->unit_type->radius;
    int terrain_class = first->unit_type->terrain_class;
    for (int parking_index = 0; parking_index < squad->unit_count; parking_index++) {
        V2 point = add(sim_get_pair_point(parking_positions, parking_index), offset);
        if (find_overlapped_area(parked, point, radius) != NO_PARKED_AREA)
            return false;
        if (!maps_is_circle_clear(point, radius, terrain_class))
            return false;
    }
    return true;
}


// `find_overlap_away_direction()` finds the first parked area that a parking position
// overlaps, and writes the direction from its center to the mean parking position to `away`.
// It returns false when no position overlaps.
static bool find_overlap_away_direction(const Squad *squad, const float *parking_positions,
                                        const ParkedAreas *parked, V2 *away) {
    float radius = sim_units[squad->first_unit_index].unit_type->radius;
    int overlapped_index = NO_PARKED_AREA;
    V2 sum = v2(0, 0);
    for (int parking_index = 0; parking_index < squad->unit_count; parking_index++) {
        V2 position = sim_get_pair_point(parking_positions, parking_index);
        sum = add(sum, position);
        if (overlapped_index == NO_PARKED_AREA)
            overlapped_index = find_overlapped_area(parked, position, radius);
    }
    if (overlapped_index == NO_PARKED_AREA)
        return false;
    V2 center = mul(sum, 1.0f / (float)squad->unit_count);
    V2 area_center = get_area_center(&parked->areas[overlapped_index]);
    *away = get_direction(sub(center, area_center), 0, v2(1, 0));
    return true;
}


// `move_formation_end()` shifts all parking positions and the route end by `offset`.
static void move_formation_end(Squad *squad, float *parking_positions, V2 offset) {
    for (int parking_index = 0; parking_index < squad->unit_count; parking_index++) {
        V2 moved = add(sim_get_pair_point(parking_positions, parking_index), offset);
        sim_set_pair_point(parking_positions, parking_index, moved);
    }
    V2 *route_end = &squad->route[squad->route_count - 1];
    *route_end = add(*route_end, offset);
}


// `coordination_shift_parking_positions()` moves the whole formation end off parked squads,
// keeping its shape, unlike `coordination_free_parking_positions()`. It tries offsets on rings up
// to `WHOLE_PARKING_MAX_RINGS` out, nearest first and starting away from the overlapped area.
void coordination_shift_parking_positions(Squad *squad, float *parking_positions) {
    ParkedAreas parked;
    find_parked_areas(squad, &parked);
    V2 away;
    if (!find_overlap_away_direction(squad, parking_positions, &parked, &away))
        return;

    float away_angle = atan2f(away.y, away.x);
    for (int ring_index = 1; ring_index <= WHOLE_PARKING_MAX_RINGS; ring_index++) {
        int point_count = FREE_PARKING_RING_POINTS * ring_index;
        for (int point_index = 0; point_index < point_count; point_index++) {
            V2 offset = get_ring_offset(away_angle, ring_index, point_index, point_count,
                                        WHOLE_PARKING_RING_METERS);
            if (!is_formation_spot_free(squad, parking_positions, offset, &parked))
                continue;
            move_formation_end(squad, parking_positions, offset);
            return;
        }
    }
}


// `coordination_stamp_parked_for_search()` works like `coordination_stamp_parked()`, but stamps
// move-ahead discs with their path search radii.
void coordination_stamp_parked_for_search(const Squad *moving_squad, V2 start, V2 end) {
    is_search_stamping = true;
    coordination_stamp_parked(moving_squad, start, end);
    is_search_stamping = false;
}


// `coordination_unstamp_parked()` restores the old values of all stamped cells, newest first, and
// clears the stamp box.
void coordination_unstamp_parked(void) {
    while (stamped_count > 0) {
        stamped_count--;
        int cell_index = stamped_cell_indices[stamped_count];
        int cell_x = sim_get_cell_x(cell_index);
        int cell_y = sim_get_cell_y(cell_index);
        gc_set_cell(cell_x, cell_y, stamped_values[stamped_count]);
    }
    stamp_box.has_cells = false;
}


int coordination_get_stamped_cell_count(void) {
    return stamped_count;
}


int coordination_take_nested_stamp_count(void) {
    int count = nested_stamp_count;
    nested_stamp_count = 0;
    return count;
}
