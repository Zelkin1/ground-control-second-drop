// This file builds the network inputs of one squad member. Each `put_*_inputs` helper writes one
// input group from `input_index` on and returns the index after it. Positions and velocities are
// relative to the unit, in its frame: x toward its right side, y ahead (`get_frame_offset()`).
//
//          y (ahead, along the heading)
//          ^
//          |
//     unit o----> x (right side)

#include "neural.h"
#include "distance_field.h"
#include "formation.h"

// Typical sizes that divide the inputs. The division brings most inputs to about -1..1.
// TODO: confirm how the values were chosen.
#define POSITION_SCALE_METERS 50.0f        // own way ahead, squad center, slot, parking position
#define NEIGHBOR_SCALE_METERS 30.0f        // positions of the nearest units
#define SQUAD_SCALE_METERS 100.0f          // centers, areas, and ways ahead of other squads
#define DESTINATION_SCALE_METERS 200.0f        // own remaining way, destinations of other squads
#define SPEED_SCALE 30.0f
#define TURN_RATE_SCALE 3.0f
#define RADIUS_SCALE_METERS 6.0f        // unit radius
#define ACCELERATION_SCALE 10.0f
#define SPREAD_SCALE_METERS 20.0f          // squad spread beyond its reference spread
#define AREA_SCALE_METERS 50.0f            // radius of the area of another squad
#define ARRIVAL_SCALE_SECONDS 60.0f        // time until another squad arrives
#define GAP_SCALE_METERS 10.0f             // gap between the bodies of two units
#define SQUAD_SIZE_SCALE 12.0f             // unit count of the squad
#define RAY_LENGTH_METERS 40.0f            // terrain ray length, and the clearance cap
#define NEIGHBOR_RANGE_METERS 80.0f        // units farther away do not count as nearest units
// The formation slots face the point this far ahead of the squad center along its way.
#define SLOT_HEADING_AHEAD_METERS 20.0f
#define SLOT_BLEND_METERS 40.0f        // remaining way where slots move to parking
#define GOAL_AHEAD_COUNT 3             // points ahead on the unit's own way
#define OTHER_AHEAD_COUNT 3            // points ahead on the way of another squad
#define NO_NEIGHBOR (-1)               // empty entry in the list of nearest units

// Distances along the way of the points ahead: from the unit on its own way, and from the
// center of another squad on that squad's way.
static const float GOAL_AHEAD_METERS[GOAL_AHEAD_COUNT] = {8, 20, 45};
static const float OTHER_AHEAD_METERS[OTHER_AHEAD_COUNT] = {20, 50, 100};

// Squad center, mean velocity, and lowest top speed, with the area of the squad: where its
// members stand while it is parked, or their final parking positions while it moves. The
// area radius reaches the outer edge of the member bodies.
typedef struct {
    V2 center;
    V2 velocity;
    float slowest_top_speed;
    V2 area_center;
    float area_radius;
} SquadSummary;


// `squash` maps any value into -1..1. It is close to linear near 0 and, unlike a clamp, keeps
// large values distinct.
static float squash(float value) {
    return value / (1 + fabsf(value));
}


// `put_local_point` writes `point` relative to `unit`, divided by `scale` and squashed, as two
// inputs: sideways, then ahead.
static int put_local_point(const Unit *unit, V2 point, float scale, float *inputs,
                           int input_index) {
    V2 offset = get_frame_offset(sub(point, unit->position), unit->heading);
    inputs[input_index] = squash(offset.x / scale);
    inputs[input_index + 1] = squash(offset.y / scale);
    return input_index + 2;
}


// `put_local_velocity` writes `velocity` relative to the velocity of `unit`, divided by
// `SPEED_SCALE`, as two inputs: sideways, then ahead.
static int put_local_velocity(const Unit *unit, V2 velocity, float *inputs, int input_index) {
    V2 local = get_frame_offset(sub(velocity, unit->velocity), unit->heading);
    inputs[input_index] = local.x / SPEED_SCALE;
    inputs[input_index + 1] = local.y / SPEED_SCALE;
    return input_index + 2;
}


// `get_member_center` returns the mean position of the squad members, or the mean of their
// final parking positions when `is_at_parking_positions` is true. The squad must have members.
static V2 get_member_center(const Squad *squad, bool is_at_parking_positions) {
    int end_index = squad->first_unit_index + squad->unit_count;
    V2 center = v2(0, 0);
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++)
        center =
            add(center, sim_get_member_point(&sim_units[unit_index], is_at_parking_positions));
    return mul(center, 1.0f / (float)squad->unit_count);
}


// `measure_spread_around` returns the largest distance of a squad member from `center`.
static float measure_spread_around(const Squad *squad, V2 center) {
    int end_index = squad->first_unit_index + squad->unit_count;
    float spread = 0;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        V2 offset = sub(sim_units[unit_index].position, center);
        spread = fmaxf(spread, len(offset));
    }
    return spread;
}


// `find_slot_near_center` takes the offset of the unit's parking position from the center of
// all parking positions, in the frame of the final facing. It applies that offset to the squad
// center `center`, in the frame of the heading toward the way ahead.
static V2 find_slot_near_center(const Unit *unit, V2 center) {
    const Squad *squad = &sim_squads[unit->squad_index];
    V2 parking_center = get_member_center(squad, true);

    // Without a field, the layout keeps the final facing (`+y` if none) and does not blend. The
    // blend share grows from 0 at `SLOT_BLEND_METERS` before the destination to 1 there.
    V2 final_facing = get_direction(squad->last_facing, LENGTH_SQUARED_EPSILON, v2(0, 1));
    V2 heading = final_facing;
    float blend = 0;
    const DistanceField *field = neural_find_squad_field(squad);
    if (field) {
        V2 ahead = neural_follow_distance_field(field, center, SLOT_HEADING_AHEAD_METERS);
        heading = get_direction(sub(ahead, center), LENGTH_SQUARED_EPSILON, final_facing);
        float remaining_meters = neural_get_field_meters(field, center);
        blend = clamp_float(1 - remaining_meters / SLOT_BLEND_METERS, 0, 1);
    }

    // Slot in the moving layout, moved toward the parking position by the blend share.
    V2 offset = get_frame_offset(sub(unit->parking_position, parking_center), final_facing);
    V2 moving_slot = add(center, get_map_offset(offset, heading));
    V2 to_parking = sub(unit->parking_position, moving_slot);
    return add(moving_slot, mul(to_parking, blend));
}


// `neural_find_formation_slot` computes the squad center for `find_slot_near_center()`. Inside
// this file, `put_squad_inputs()` passes the center that it already has instead.
V2 neural_find_formation_slot(const Unit *unit) {
    const Squad *squad = &sim_squads[unit->squad_index];
    return find_slot_near_center(unit, get_member_center(squad, false));
}


// `summarize_squad` computes the `SquadSummary` of `squad`. The squad must have members.
static SquadSummary summarize_squad(const Squad *squad) {
    int end_index = squad->first_unit_index + squad->unit_count;
    bool is_parked = !sim_is_squad_busy(squad);
    V2 velocity_sum = v2(0, 0);
    V2 area_sum = v2(0, 0);
    float slowest = LARGE_VALUE;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *member = &sim_units[unit_index];
        velocity_sum = add(velocity_sum, member->velocity);
        area_sum = add(area_sum, sim_get_member_point(member, !is_parked));
        slowest = fminf(slowest, member->top_speed);
    }

    // Area radius around the area center, out to the far edge of each member body.
    float share = 1.0f / (float)squad->unit_count;
    V2 area_center = mul(area_sum, share);
    float radius = 0;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        const Unit *member = &sim_units[unit_index];
        V2 point = sim_get_member_point(member, !is_parked);
        float reach = len(sub(point, area_center)) + member->unit_type->radius;
        radius = fmaxf(radius, reach);
    }
    return (SquadSummary){
        .center = get_member_center(squad, false),
        .velocity = mul(velocity_sum, share),
        .slowest_top_speed = slowest,
        .area_center = area_center,
        .area_radius = radius,
    };
}


// `put_own_inputs` writes the motion and unit type of `unit`: its speed ahead and sideways, top
// speed, turn rate, radius, acceleration minus friction, and 1 for infantry or 0 otherwise.
static int put_own_inputs(const Unit *unit, float *inputs, int input_index) {
    const UnitType *unit_type = unit->unit_type;
    V2 velocity = get_frame_offset(unit->velocity, unit->heading);
    float net_acceleration = unit->acceleration - unit_type->friction;
    inputs[input_index] = velocity.y / SPEED_SCALE;
    inputs[input_index + 1] = velocity.x / SPEED_SCALE;
    inputs[input_index + 2] = unit->top_speed / SPEED_SCALE;
    inputs[input_index + 3] = unit_type->turn_rate / TURN_RATE_SCALE;
    inputs[input_index + 4] = unit_type->radius / RADIUS_SCALE_METERS;
    inputs[input_index + 5] = net_acceleration / ACCELERATION_SCALE;
    inputs[input_index + 6] = sim_is_infantry_type(unit_type) ? 1 : 0;
    return input_index + NEURAL_OWN_INPUT_COUNT;
}


// `put_goal_inputs` writes the unit's way to its destination: the remaining way along the
// squad distance field, the points ahead on it, and the direction to the first point. Then it
// writes the final parking position, and 1 when `maps_is_way_clear()` reports the way there clear.
static int put_goal_inputs(const Squad *squad, const Unit *unit, float *inputs, int input_index) {
    // Without a field, the remaining way, the points ahead, and the direction stay zero.
    int i = input_index;
    const DistanceField *field = neural_find_squad_field(squad);
    int way_input_count = 1 + 2 * GOAL_AHEAD_COUNT + 2;
    for (int value_index = 0; value_index < way_input_count; value_index++)
        inputs[i + value_index] = 0;
    if (field) {
        float d = neural_get_field_meters(field, unit->position);        // remaining way
        inputs[i] = squash(d / DESTINATION_SCALE_METERS);
        V2 first = unit->position;
        for (int point_index = 0; point_index < GOAL_AHEAD_COUNT; point_index++) {
            float ahead = GOAL_AHEAD_METERS[point_index];
            V2 point = neural_follow_distance_field(field, unit->position, ahead);
            if (point_index == 0)
                first = point;
            int point_input_index = i + 1 + 2 * point_index;
            put_local_point(unit, point, POSITION_SCALE_METERS, inputs, point_input_index);
        }

        // A zero direction when the first point is the unit position, as at the destination.
        V2 direction = get_direction(sub(first, unit->position), LENGTH_SQUARED_EPSILON, v2(0, 0));
        V2 local = get_frame_offset(direction, unit->heading);
        inputs[i + 1 + 2 * GOAL_AHEAD_COUNT] = local.x;
        inputs[i + 2 + 2 * GOAL_AHEAD_COUNT] = local.y;
    }

    // Final parking position.
    i += way_input_count;
    i = put_local_point(unit, unit->parking_position, POSITION_SCALE_METERS, inputs, i);
    inputs[i] = maps_is_way_clear(unit, unit->parking_position) ? 1 : 0;
    return i + 1;
}


// `put_squad_inputs` writes the squad center and mean velocity, its spread beyond the squad's
// `spread_reference`, its unit count, the ratio of its lowest top speed to the unit's top
// speed, and the unit's formation slot.
static int put_squad_inputs(const Squad *squad, const Unit *unit, float *inputs, int input_index) {
    SquadSummary summary = summarize_squad(squad);
    float spread = measure_spread_around(squad, summary.center);
    float spread_excess = spread - squad->spread_reference;
    int i = put_local_point(unit, summary.center, POSITION_SCALE_METERS, inputs, input_index);
    i = put_local_velocity(unit, summary.velocity, inputs, i);
    inputs[i] = squash(spread_excess / SPREAD_SCALE_METERS);
    inputs[i + 1] = (float)squad->unit_count / SQUAD_SIZE_SCALE;
    inputs[i + 2] = summary.slowest_top_speed / unit->top_speed;
    V2 slot = find_slot_near_center(unit, summary.center);
    return put_local_point(unit, slot, POSITION_SCALE_METERS, inputs, i + 3);
}


// `put_terrain_inputs` casts rays evenly around the unit, starting at its heading and turning
// toward its right side. Each ray input is 0 when the whole ray is free and 1 when terrain
// blocks it at the unit. The last input is the clearance at the unit's cell.
//
//   Ray indexes, facing along the heading (16 rays, one every 22.5 degrees, even ones shown):
//
//               0
//          14   ^   2
//               |
//      12 ------o------ 4
//               |
//          10       6
//               8
//
static int put_terrain_inputs(const Unit *unit, float *inputs, int input_index) {
    int terrain_class = unit->unit_type->terrain_class;
    float step_angle = 2 * PI / NEURAL_RAY_COUNT;
    for (int ray_index = 0; ray_index < NEURAL_RAY_COUNT; ray_index++) {
        float angle = unit->angle + (float)ray_index * step_angle;
        V2 direction = v2(sinf(angle), cosf(angle));
        float free_distance = route_measure_free_distance(unit->position, direction, terrain_class,
                                                          RAY_LENGTH_METERS);
        inputs[input_index + ray_index] = 1 - free_distance / RAY_LENGTH_METERS;
    }

    // The clearance is capped at the ray length to keep the input within 0..1.
    int cell_x = sim_get_cell_coordinate(unit->position.x);
    int cell_y = sim_get_cell_coordinate(unit->position.y);
    float clearance = maps_get_clearance_meters(cell_x, cell_y, terrain_class);
    float capped = fminf(clearance, RAY_LENGTH_METERS);
    inputs[input_index + NEURAL_RAY_COUNT] = capped / RAY_LENGTH_METERS;
    return input_index + NEURAL_TERRAIN_INPUT_COUNT;
}


// `measure_body_gap` returns the gap between the bodies of two units, negative when they
// overlap.
static float measure_body_gap(const Unit *unit, const Unit *other) {
    float d = len(sub(other->position, unit->position));        // center distance
    return d - unit->unit_type->radius - other->unit_type->radius;
}


// `insert_nearest` inserts a candidate into `nearest`, a list of `entry_count` entries sorted by
// ascending `distances`. The last entry drops off the end, and a candidate farther than all
// entries is not inserted. Callers set the empty entries to `LARGE_VALUE`.
static void insert_nearest(int *nearest, float *distances, int entry_count, int candidate_index,
                           float distance) {
    int place_index = entry_count;
    while (place_index > 0 && distances[place_index - 1] > distance)
        place_index--;
    if (place_index == entry_count)
        return;
    for (int moved_index = entry_count - 1; moved_index > place_index; moved_index--) {
        nearest[moved_index] = nearest[moved_index - 1];
        distances[moved_index] = distances[moved_index - 1];
    }
    nearest[place_index] = candidate_index;
    distances[place_index] = distance;
}


// `find_nearest_units` fills `nearest` with up to `NEURAL_NEIGHBOR_COUNT` other units, ordered
// by body gap. Only units within `NEIGHBOR_RANGE_METERS`, center to center, count; carried
// units do not.
static void find_nearest_units(int unit_index, int *nearest) {
    const Unit *unit = &sim_units[unit_index];
    float gaps[NEURAL_NEIGHBOR_COUNT];
    for (int entry_index = 0; entry_index < NEURAL_NEIGHBOR_COUNT; entry_index++) {
        nearest[entry_index] = NO_NEIGHBOR;
        gaps[entry_index] = LARGE_VALUE;
    }

    // Candidates in range, kept sorted by gap.
    float range_squared = NEIGHBOR_RANGE_METERS * NEIGHBOR_RANGE_METERS;
    for (int other_index = 0; other_index < sim_unit_count; other_index++) {
        const Unit *other = &sim_units[other_index];
        if (other_index == unit_index || other->is_carried)
            continue;
        if (length_squared(sub(other->position, unit->position)) > range_squared)
            continue;
        float gap = measure_body_gap(unit, other);
        insert_nearest(nearest, gaps, NEURAL_NEIGHBOR_COUNT, other_index, gap);
    }
}


// `put_neighbor_inputs` writes for each nearest unit: 1 for presence, its position and
// velocity relative to the unit, the body gap, its radius, 1 when it is in the same squad, and
// 1 when it is parked. The inputs of an empty entry are all zero.
static int put_neighbor_inputs(int unit_index, float *inputs, int input_index) {
    const Unit *unit = &sim_units[unit_index];
    int nearest[NEURAL_NEIGHBOR_COUNT];
    find_nearest_units(unit_index, nearest);
    for (int entry_index = 0; entry_index < NEURAL_NEIGHBOR_COUNT; entry_index++) {
        int i = input_index + entry_index * NEURAL_NEIGHBOR_INPUT_COUNT;
        if (nearest[entry_index] == NO_NEIGHBOR) {
            for (int value_index = 0; value_index < NEURAL_NEIGHBOR_INPUT_COUNT; value_index++)
                inputs[i + value_index] = 0;
            continue;
        }
        const Unit *other = &sim_units[nearest[entry_index]];
        bool is_parked = other->is_stopped || !sim_is_squad_busy(&sim_squads[other->squad_index]);
        inputs[i] = 1;
        put_local_point(unit, other->position, NEIGHBOR_SCALE_METERS, inputs, i + 1);
        put_local_velocity(unit, other->velocity, inputs, i + 3);
        inputs[i + 5] = squash(measure_body_gap(unit, other) / GAP_SCALE_METERS);
        inputs[i + 6] = other->unit_type->radius / RADIUS_SCALE_METERS;
        inputs[i + 7] = other->squad_index == unit->squad_index ? 1 : 0;
        inputs[i + 8] = is_parked ? 1 : 0;
    }
    return input_index + NEURAL_NEIGHBOR_COUNT * NEURAL_NEIGHBOR_INPUT_COUNT;
}


// `find_nearest_squads` fills `nearest` with up to `NEURAL_OTHER_SQUAD_COUNT` squads other than
// the unit's own, ordered by the distance of their centers from the unit. Empty squads do not
// count.
static void find_nearest_squads(const Unit *unit, int *nearest) {
    float distances[NEURAL_OTHER_SQUAD_COUNT];
    for (int entry_index = 0; entry_index < NEURAL_OTHER_SQUAD_COUNT; entry_index++) {
        nearest[entry_index] = NO_SQUAD;
        distances[entry_index] = LARGE_VALUE;
    }

    // Candidate squads, kept sorted by distance.
    for (int squad_index = 0; squad_index < sim_squad_count; squad_index++) {
        const Squad *squad = &sim_squads[squad_index];
        if (squad_index == unit->squad_index || squad->unit_count == 0)
            continue;
        V2 center = get_member_center(squad, false);
        float d = len(sub(center, unit->position));
        insert_nearest(nearest, distances, NEURAL_OTHER_SQUAD_COUNT, squad_index, d);
    }
}


// `put_one_squad_inputs` writes for squad `other`: 1 for presence, its center, its velocity
// relative to the unit, its lowest top speed, 1 when it is parked, its destination, its area
// center and radius, the points ahead on its way, and its time to arrive at its lowest top
// speed. A parked squad has its area center as destination and no way ahead.
static void put_one_squad_inputs(const Unit *unit, const Squad *other, float *inputs,
                                 int input_index) {
    SquadSummary summary = summarize_squad(other);
    bool is_parked = !sim_is_squad_busy(other);
    const DistanceField *field = is_parked ? NULL : neural_find_squad_field(other);
    V2 destination = is_parked ? summary.area_center : other->destination;
    int i = input_index;
    inputs[i] = 1;
    i = put_local_point(unit, summary.center, SQUAD_SCALE_METERS, inputs, i + 1);
    i = put_local_velocity(unit, summary.velocity, inputs, i);
    inputs[i] = summary.slowest_top_speed / SPEED_SCALE;
    inputs[i + 1] = is_parked ? 1 : 0;
    i = put_local_point(unit, destination, DESTINATION_SCALE_METERS, inputs, i + 2);
    i = put_local_point(unit, summary.area_center, SQUAD_SCALE_METERS, inputs, i);
    inputs[i] = summary.area_radius / AREA_SCALE_METERS;
    i++;

    // Without a way ahead, the points ahead stay at the squad center and the arrival time is 0.
    float arrival_seconds = 0;
    for (int point_index = 0; point_index < OTHER_AHEAD_COUNT; point_index++) {
        V2 point = summary.center;
        if (field)
            point = neural_follow_distance_field(field, summary.center,
                                                 OTHER_AHEAD_METERS[point_index]);
        i = put_local_point(unit, point, SQUAD_SCALE_METERS, inputs, i);
    }
    if (field) {
        float d = neural_get_field_meters(field, summary.center);        // remaining way
        arrival_seconds = d / summary.slowest_top_speed;
    }
    inputs[i] = squash(arrival_seconds / ARRIVAL_SCALE_SECONDS);
}


// `put_other_squads_inputs` writes one entry for each of the nearest other squads. The inputs
// of an empty entry are all zero.
static int put_other_squads_inputs(const Unit *unit, float *inputs, int input_index) {
    int nearest[NEURAL_OTHER_SQUAD_COUNT];
    find_nearest_squads(unit, nearest);
    for (int entry_index = 0; entry_index < NEURAL_OTHER_SQUAD_COUNT; entry_index++) {
        int i = input_index + entry_index * NEURAL_OTHER_SQUAD_INPUT_COUNT;
        if (nearest[entry_index] == NO_SQUAD) {
            for (int value_index = 0; value_index < NEURAL_OTHER_SQUAD_INPUT_COUNT; value_index++)
                inputs[i + value_index] = 0;
            continue;
        }
        put_one_squad_inputs(unit, &sim_squads[nearest[entry_index]], inputs, i);
    }
    return input_index + NEURAL_OTHER_SQUAD_COUNT * NEURAL_OTHER_SQUAD_INPUT_COUNT;
}


// `neural_build_inputs` writes the input groups in the order of their sizes in neural.h.
void neural_build_inputs(int unit_index, float *inputs) {
    const Unit *unit = &sim_units[unit_index];
    const Squad *squad = &sim_squads[unit->squad_index];
    int i = put_own_inputs(unit, inputs, 0);
    i = put_goal_inputs(squad, unit, inputs, i);
    i = put_squad_inputs(squad, unit, inputs, i);
    i = put_terrain_inputs(unit, inputs, i);
    i = put_neighbor_inputs(unit_index, inputs, i);
    put_other_squads_inputs(unit, inputs, i);
}
