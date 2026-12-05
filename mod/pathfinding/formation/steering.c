// This file steers each squad member for one tick while its squad moves in formation. Each
// member follows its slot, and the slot moves with the squad anchor along the route. When the
// slot is far or out of sight, the member drives back to its lane instead. ORCA avoidance,
// detours, bend speed limits, and the final approach to the parking position are applied on
// top.

#include <string.h>

#include "sim.h"
#include "formation.h"
#include "neural.h"

#define PROGRESS_BEHIND_METERS 10.0f            // route progress search window behind the unit
#define PROGRESS_AHEAD_METERS 30.0f             // route progress search window ahead
#define REJOIN_BEHIND_METERS 12.0f              // lag behind the slot that starts a rejoin
#define REJOIN_LOOK_METERS 10.0f                // farthest rejoin point ahead of the unit
#define REJOIN_STEP_METERS 2.5f                 // spacing of rejoin point candidates
#define NO_LANE_REJOIN_METERS 60.0f             // farthest rejoin point when lanes are off
#define PURSUIT_MIN_METERS 6.0f                 // shortest pursuit look distance
#define PURSUIT_MAX_METERS 16.0f                // longest pursuit look distance
#define PURSUIT_STEP_METERS 2.0f                // spacing of pursuit point candidates
#define PURSUIT_MIN_AHEAD_METERS 2.0f           // nearest pursuit point candidate
#define CATCH_UP_GAIN 0.8f                      // extra speed per meter of lag behind the slot
#define AHEAD_SPEED_FLOOR_FRACTION 0.5f         // ahead of the slot: min share of anchor speed
#define AHEAD_DECELERATION_FRACTION 0.2f        // ahead of the slot: braking, share of friction
#define COLUMN_AHEAD_SPEED_FLOOR_FRACTION 0.2f         // same as above, in a column
#define COLUMN_AHEAD_DECELERATION_FRACTION 0.5f        // same as above, in a column
// Units with less friction than this limit brake ahead of their slot at the full deceleration
// share (see `slow_down_ahead`): only the Order light tank (friction 30; other types 65 to 100).
#define LOW_FRICTION_LIMIT 50.0f
#define SLOT_GAIN 0.8f                            // correction speed per meter of slot offset
#define ARRIVAL_BRAKING_FRACTION 0.7f             // share of friction planned for arrival braking
#define ARRIVAL_SLACK_METERS 0.5f                 // arrival braking ends this far before target
#define END_BRAKING_FRACTION 0.3f                 // share of friction planned to brake at parking
#define AVOIDANCE_MIN_CHANGE_SQUARED 0.25f        // smaller ORCA changes are ignored (0.5 m/s)
#define WAIT_SPEED_FRACTION 0.25f                 // slower share of top speed counts as waiting
#define ORCA_WAIT_LIMIT_SECONDS 3.0f              // longer ORCA waits turn avoidance off
#define AVOIDANCE_OFF_SECONDS 2.0f                // how long avoidance then stays off
#define BEND_LOOK_MIN_METERS 8.0f                 // shortest look distance to the bend point
#define BEND_MIN_DISTANCE_METERS 1.0f             // nearer bend points do not limit speed
#define BEND_MIN_SINE 0.05f                       // smaller bend angles count as straight
#define BRAKE_LOOK_MARGIN_METERS 1.0f             // shortest brake look distance past the radius
#define STEER_MIN_DISTANCE_METERS 0.5f            // nearer targets give no steering
#define WAIT_AHEAD_MIN_COSINE 0.87f               // facing within about 30 degrees of formation
#define REVERSE_ALIGN_COSINE 0.95f                // rear within about 18 degrees of the target

// The point a unit drives toward this tick, and how it drives there.
typedef struct {
    V2 point;
    bool is_rejoining;        // drive straight to `point` to get back onto the lane
    bool is_pursuing;         // chase a lane point ahead at `pursuit_speed`
    float pursuit_speed;
} DriveTarget;


// `is_rejoin_point_usable` checks that a rejoin candidate is farther than the unit `reach` and
// that the unit fits there without touching terrain. With `--smoothdriving` off, every
// candidate is accepted.
static bool is_rejoin_point_usable(const Unit *unit, V2 point, float reach_squared) {
    if (!switches_is_smooth_driving_on)
        return true;

    // A candidate within `reach` would count as reached at once, and rejoining there would not
    // move the unit.
    if (length_squared(sub(point, unit->position)) <= reach_squared)
        return false;
    return maps_is_circle_clear(point, unit->unit_type->radius, unit->unit_type->terrain_class);
}


// `find_rejoin_target` picks the point a unit drives to when it gets back onto its lane: the
// farthest usable point in a straight line of sight, up to `REJOIN_LOOK_METERS` ahead of the
// unit and no farther than its slot. Lane points are tried first, then route points.
//
//   Route distances ahead of the unit, facing along the route:
//
//   unit                                   slot, or `REJOIN_LOOK_METERS` ahead if nearer
//    o-----x-----x-----x-----x-----x-----x-----x
//          <---------- tried from the far end, every `REJOIN_STEP_METERS`
//
static V2 find_rejoin_target(const Squad *squad, const Unit *unit, V2 slot, float slot_distance) {
    float slot_ahead = slot_distance - unit->route_progress;
    float start = clamp_float(slot_ahead, 0, REJOIN_LOOK_METERS);
    float reach_squared = unit->reach * unit->reach;
    for (int try_index = 0; try_index <= 1; try_index++) {
        bool is_on_route = try_index == 1;
        float ahead = start;
        while (ahead >= 0) {
            float d = unit->route_progress + ahead;        // route distance of the candidate
            V2 point;
            if (is_on_route) {
                V2 unused;
                point = route_get_extended_point(squad, d, &unused);
            } else {
                point = formation_get_lane_point(squad, unit, d);
            }
            bool is_usable = is_rejoin_point_usable(unit, point, reach_squared);
            if (is_usable && maps_is_way_clear(unit, point))
                return point;
            ahead -= REJOIN_STEP_METERS;
        }
    }

    // No candidate is usable. The last fallback, the route point at the unit route progress,
    // can be out of sight.
    if (switches_is_smooth_driving_on) {
        if (maps_is_way_clear(unit, slot))
            return slot;
        V2 lane_point = formation_get_lane_point(squad, unit, unit->route_progress);
        if (maps_is_way_clear(unit, lane_point))
            return lane_point;
    }
    V2 unused;
    return route_get_extended_point(squad, unit->route_progress, &unused);
}


// `find_pursuit_target` looks for a lane point ahead of the unit in a straight line of sight,
// in the way of pure pursuit steering. The look distance grows with speed, and nearer points
// are tried when the farthest is hidden. It returns false when no point is in sight.
static bool find_pursuit_target(const Squad *squad, const Unit *unit, V2 *target) {
    float look_seconds = formation_get_tuning(unit->unit_type)->pursuit_look_seconds;
    float look = look_seconds * len(unit->velocity);
    float ahead = clamp_float(look, PURSUIT_MIN_METERS, PURSUIT_MAX_METERS);
    while (ahead >= PURSUIT_MIN_AHEAD_METERS) {
        V2 point = formation_get_lane_point(squad, unit, unit->route_progress + ahead);
        if (maps_is_way_clear(unit, point)) {
            *target = point;
            return true;
        }
        ahead -= PURSUIT_STEP_METERS;
    }
    return false;
}


// `slow_down_ahead` limits how much a unit ahead of its slot slows down to let the slot catch
// up. Its speed stays above a share of the anchor speed and drops by at most a gentle
// deceleration per tick. Without `--smoothdriving`, the catch-up speed is used as it is.
static float slow_down_ahead(const Squad *squad, const Unit *unit, float catch_up_speed) {
    if (!switches_is_smooth_driving_on)
        return catch_up_speed;

    // In a column, the floor is lower and the braking stronger. Otherwise, members that drop
    // back slowly would run into the members that merge in front of them.
    float floor_fraction = AHEAD_SPEED_FLOOR_FRACTION;
    float deceleration_fraction = AHEAD_DECELERATION_FRACTION;
    if (squad->is_in_column) {
        floor_fraction = COLUMN_AHEAD_SPEED_FLOOR_FRACTION;
        deceleration_fraction = COLUMN_AHEAD_DECELERATION_FRACTION;
    }

    float v_floor = floor_fraction * squad->anchor_speed;                   // lowest speed
    float decel = deceleration_fraction * unit->unit_type->friction;        // gentle deceleration

    // `mover_accelerate_toward_speed` closes the gap to the target speed over
    // `FORM_SPEED_TIME_CONSTANT_SECONDS`. A target one tick of `decel` below the speed thus
    // brakes at only 16% of `decel` at a 16 ms game frame, and less at shorter ticks. A unit
    // with less friction than `LOW_FRICTION_LIMIT` would then keep its speed while the anchor
    // slows, and run far ahead of the formation. It gets a target one time constant of `decel`
    // below, and this target brakes at `decel`. Other units keep the weak braking; full
    // braking for them gave worse averages.
    float decel_seconds = sim_tick_seconds;        // braking time
    float braked_speed = len(unit->velocity);
    if (unit->unit_type->friction < LOW_FRICTION_LIMIT) {
        decel_seconds = FORM_SPEED_TIME_CONSTANT_SECONDS;
        // The throttle sets the speed along the drive direction, and a sliding hover moves
        // faster than that. Braking from its total speed would brake too little. The other
        // units keep their total speed; the drive speed for all units made the Phoenix
        // averages worse in 50-seed tests.
        braked_speed = dot(unit->velocity, sim_get_drive_direction(unit));
    }
    float v_gentle = braked_speed - decel * decel_seconds;        // braked target
    float v_min = fmaxf(v_floor, v_gentle);
    return fmaxf(catch_up_speed, v_min);
}


// `find_rejoin_target_without_lanes` picks the rejoin point when lanes are off: the farthest
// point in sight between the unit and the anchor, at most `NO_LANE_REJOIN_METERS` ahead. When
// none is in sight, it falls back to the point at the unit route progress.
static V2 find_rejoin_target_without_lanes(const Squad *squad, const Unit *unit) {
    float best = unit->route_progress;                                 // best route distance
    float d_max = unit->route_progress + NO_LANE_REJOIN_METERS;        // farthest route distance
    float d = fminf(squad->anchor_distance, d_max);                    // candidate route distance
    while (d > unit->route_progress) {
        V2 point = formation_get_lane_point(squad, unit, d);
        if (maps_is_way_clear(unit, point)) {
            best = d;
            break;
        }
        d -= REJOIN_STEP_METERS;
    }
    return formation_get_lane_point(squad, unit, best);
}


// `get_velocity_toward` returns the velocity of the given speed along `to_point`. `distance` is
// the length of `to_point`, and a zero distance gives a zero velocity.
static V2 get_velocity_toward(V2 to_point, float distance, float speed) {
    float factor = 0;
    if (distance > 0)
        factor = speed / distance;
    return mul(to_point, factor);
}


// `apply_avoidance` replaces the preferred velocity with the ORCA velocity that avoids all
// nearby units, and tracks how long the unit waits for others while avoiding. With `--orca`
// off, it keeps the preferred velocity.
static V2 apply_avoidance(int unit_index, V2 preferred) {
    if (!switches_is_orca_on)
        return preferred;
    Unit *unit = &sim_units[unit_index];
    V2 v_new = formation_compute_orca_velocity(unit_index, preferred, ORCA_AVOID_ALL);
    V2 ahead = add(unit->position, v_new);
    unit->avoidance_off_seconds -= sim_tick_seconds;

    // Keep the preferred velocity while avoidance is turned off, when ORCA changes it only
    // slightly, or when the point that the ORCA velocity reaches in 1 second is out of sight.
    bool is_avoidance_on = unit->avoidance_off_seconds <= 0;
    bool is_changed = length_squared(sub(v_new, preferred)) >= AVOIDANCE_MIN_CHANGE_SQUARED;
    if (!is_avoidance_on || !is_changed || !maps_is_way_clear(unit, ahead))
        return preferred;
    unit->is_orca_avoiding = true;
    unit->orca_avoidance_seconds += sim_tick_seconds;

    // A unit that stays nearly still while its preferred velocity is fast is waiting. After
    // `ORCA_WAIT_LIMIT_SECONDS` of waiting, it drives on without avoidance for
    // `AVOIDANCE_OFF_SECONDS`. TODO: confirm the purpose, such as ending mutual waits.
    float v_wait = WAIT_SPEED_FRACTION * unit->top_speed;
    bool is_waiting = len(unit->velocity) < v_wait && len(preferred) > v_wait;
    if (is_waiting)
        unit->orca_wait_seconds += sim_tick_seconds;
    else
        unit->orca_wait_seconds = 0;
    if (unit->orca_wait_seconds > ORCA_WAIT_LIMIT_SECONDS) {
        unit->orca_wait_seconds = 0;
        unit->avoidance_off_seconds = AVOIDANCE_OFF_SECONDS;
    }
    return v_new;
}


// `get_bend_point_distance` returns the route distance of the lane point that sets the bend
// speed limit. The look distance grows with speed. It runs only with `--smoothdriving` on.
static float get_bend_point_distance(const Unit *unit, float speed) {
    float look_seconds = formation_get_tuning(unit->unit_type)->far_bend_look_seconds;
    float look = fmaxf(BEND_LOOK_MIN_METERS, look_seconds * speed);
    return unit->route_progress + look;
}


// `limit_speed_for_bend` caps the target speed so that the unit can turn onto a lane point
// ahead. It uses the circular arc that is tangent to the heading and passes through the point:
//
//                    * bend point
//                  /
//             c  /
//              /  theta
//   unit   o -------------> heading
//
static float limit_speed_for_bend(const Squad *squad, const Unit *unit, float target_speed) {
    float speed = len(unit->velocity);
    float d = get_bend_point_distance(unit, speed);        // bend point route distance
    V2 bend_point = formation_get_lane_point(squad, unit, d);
    V2 chord = sub(bend_point, unit->position);
    float c = len(chord);        // chord length
    if (c <= BEND_MIN_DISTANCE_METERS)
        return target_speed;
    float sine = fabsf(det2(unit->heading, chord)) / c;
    if (sine <= BEND_MIN_SINE)
        return target_speed;

    // The arc radius is `c / (2 sin(theta))`, and the turn rate allows speeds up to
    // `turn_rate * radius` on it. Route smoothing uses the same `BEND_SPEED_MARGIN`: it widens
    // bends to a radius of at least `top_speed / (BEND_SPEED_MARGIN * turn_rate)`, where this
    // limit allows full speed. The floor keeps units moving through sharp bends.
    float v_arc = unit->unit_type->turn_rate * c / (2 * sine);
    float v_bend = v_arc * BEND_SPEED_MARGIN;
    float v_floor = BEND_FLOOR_FRACTION * unit->top_speed;
    float v_max = fmaxf(v_bend, v_floor);
    return fminf(target_speed, v_max);
}


// `steer_proportionally` returns a steering value proportional to the heading error, with the
// sign convention of `mover_steer_to()`. The value saturates at an error equal to the angle that
// the unit turns in its faction heading time constant.
static float steer_proportionally(const Unit *unit, V2 direction) {
    if (length_squared(direction) == 0)
        return 0;
    float cross = det2(unit->heading, direction);
    float alignment = dot(unit->heading, direction);
    float angle = atan2f(cross, alignment);
    float time_constant = formation_get_tuning(unit->unit_type)->heading_time_constant_seconds;
    float turn = unit->unit_type->turn_rate * time_constant;
    return clamp_float(-angle / turn, -1, 1);
}


// `formation_steer_toward` steers the unit to move along `direction`. While the unit reverses, its
// rear points there. With `--smoothdriving`, it uses proportional steering instead of the game
// steering of `mover_steer_to()`.
float formation_steer_toward(const Unit *unit, V2 direction) {
    V2 heading_target = sim_get_heading_target(unit, direction);
    if (switches_is_smooth_driving_on)
        return steer_proportionally(unit, heading_target);
    return mover_steer_to(unit, heading_target);
}


// `get_pursuit_speed` returns the anchor speed plus a catch-up speed proportional to the lag
// `behind_slot`, measured along the route. A negative lag means the unit is ahead of its slot.
static float get_pursuit_speed(const Squad *squad, const Unit *unit, float behind_slot) {
    float v = squad->anchor_speed + CATCH_UP_GAIN * behind_slot;
    if (behind_slot < 0)
        v = slow_down_ahead(squad, unit, v);
    return clamp_float(v, 0, unit->top_speed);
}


// `get_turn_in_speed` returns the highest speed that still lets the unit curve into its
// parking position, `to_parking` away, without passing it. A faster unit would overshoot and
// loop back. It is used with `--smoothdriving` on.
static float get_turn_in_speed(const Unit *unit, V2 to_parking, float parking_distance) {
    // The motion direction is the velocity direction, or the drive direction when the unit
    // barely moves.
    float speed = len(unit->velocity);
    V2 motion = sim_get_drive_direction(unit);
    if (speed > STEER_MIN_SPEED)
        motion = mul(unit->velocity, 1 / speed);

    // The turn-in circle touches the motion direction at the unit and passes through the
    // parking position. For the angle `a` between the motion direction and `to_parking`, and
    // the parking distance `d`, its radius is `R = d / (2 sin a)`. A parking position behind
    // the unit counts as `sin a = 1`, the smallest circle, and one straight ahead sets no limit.
    float sine = 1;
    if (dot(motion, to_parking) > 0 && parking_distance > 0)
        sine = fabsf(det2(motion, to_parking)) / parking_distance;
    if (sine <= 0)
        return LARGE_VALUE;
    float radius = parking_distance / (2 * sine);

    // Above `turn_rate * R`, the heading could not turn fast enough. Above
    // `sqrt(acceleration * R)`, the throttle could not bend the velocity enough: the velocity
    // lags the heading, most of all for hover units with their low friction.
    float turn_limited_speed = unit->unit_type->turn_rate * radius;
    float acceleration_limited_speed = sqrtf(unit->acceleration * radius);
    return fminf(turn_limited_speed, acceleration_limited_speed);
}


// `get_end_speed` returns the highest speed that still lets the unit stop at the parking
// position, `to_parking` away, with `END_BRAKING_FRACTION` of its friction, using `v^2 = 2 a d`
// over the distance left after this tick. With `--smoothdriving` on, `get_turn_in_speed` also
// caps it.
static float get_end_speed(const Unit *unit, V2 to_parking, float parking_distance, float speed) {
    float friction = unit->unit_type->friction;
    float d = fmaxf(0, parking_distance - speed * sim_tick_seconds);        // braking distance
    float v_squared = 2 * END_BRAKING_FRACTION * friction * d;
    float v = sqrtf(v_squared);
    if (switches_is_smooth_driving_on)
        v = fminf(v, get_turn_in_speed(unit, to_parking, parking_distance));
    return fminf(unit->top_speed, v);
}


// `is_waiting_ahead` checks whether a unit that drives at its slot should wait for the slot
// instead: the unit faces along the formation, its slot lies behind it, and the preferred
// velocity barely moves it forward. Driving on, the unit could turn around toward its slot.
static bool is_waiting_ahead(const Unit *unit, V2 forward, V2 to_target, V2 preferred,
                             bool is_driving_at_slot) {
    if (!switches_is_smooth_driving_on || !is_driving_at_slot)
        return false;
    V2 drive = sim_get_drive_direction(unit);
    bool is_facing_forward = dot(drive, forward) >= WAIT_AHEAD_MIN_COSINE;
    bool is_slot_behind = dot(to_target, drive) < 0;
    bool is_slow_forward = dot(preferred, drive) < STEER_MIN_SPEED;
    return is_facing_forward && is_slot_behind && is_slow_forward;
}


// `update_route_progress` moves the unit route progress to the route point nearest to the
// unit, searched in a window around the last progress. With `--smoothdriving`, progress can
// move back; without it, progress only moves forward. TODO: confirm why the two cases differ.
static void update_route_progress(const Squad *squad, Unit *unit) {
    if (switches_is_smooth_driving_on) {
        float from = fmaxf(0, unit->route_progress - PROGRESS_BEHIND_METERS);
        float to = unit->route_progress + PROGRESS_AHEAD_METERS;
        unit->route_progress = formation_project_onto_route(squad, unit->position, from, to);
        return;
    }
    float from = unit->route_progress;
    float to = unit->route_progress + PROGRESS_AHEAD_METERS;
    float projected = formation_project_onto_route(squad, unit->position, from, to);
    unit->route_progress = fmaxf(unit->route_progress, projected);
}


// `choose_drive_target` picks how the unit drives this tick. It drives at its slot when the
// slot is in sight, and rejoins its lane when the slot is out of sight or too far ahead. With
// `--smoothdriving` on, a unit far from its slot pursues a lane point ahead instead.
static DriveTarget choose_drive_target(const Squad *squad, const Unit *unit, V2 slot,
                                       float slot_distance, float anchor_remaining_meters) {
    DriveTarget drive = {
        .point = slot,
        .is_rejoining = false,
        .is_pursuing = false,
        .pursuit_speed = 0,
    };
    if (!switches_is_smooth_driving_on) {
        drive.is_rejoining = !maps_is_way_clear(unit, slot);
        if (drive.is_rejoining)
            drive.point = find_rejoin_target_without_lanes(squad, unit);
        return drive;
    }

    // Pursuit stops within `END_BLEND_METERS` of the route end, and the unit drives at its
    // slot when no pursuit point is in sight.
    float behind_slot = slot_distance - unit->route_progress;
    drive.is_rejoining = behind_slot > REJOIN_BEHIND_METERS || !maps_is_way_clear(unit, slot);
    bool is_before_end_blend = anchor_remaining_meters > END_BLEND_METERS;
    float pursuit_slot_meters = formation_get_tuning(unit->unit_type)->pursuit_slot_meters;
    bool is_far_from_slot = len(sub(slot, unit->position)) > pursuit_slot_meters;
    if (drive.is_rejoining) {
        drive.point = find_rejoin_target(squad, unit, slot, slot_distance);
    } else if (is_before_end_blend && is_far_from_slot) {
        drive.is_pursuing = find_pursuit_target(squad, unit, &drive.point);
        drive.pursuit_speed = get_pursuit_speed(squad, unit, behind_slot);
    }
    return drive;
}


// `apply_end_section` handles the end section before the anchor reaches the route end, with the
// `--smoothdriving` on and no detour. The unit drives straight to its parking position when it is
// in sight, and rejoins otherwise. Returns true in the first case.
static bool apply_end_section(const Unit *unit, float anchor_remaining_meters, bool is_detouring,
                              DriveTarget *drive) {
    // The end section is at least `END_BLEND_METERS` long, and grows to the braking distance
    // from top speed with `END_BRAKING_FRACTION` of the friction (50 m for the Order light tank;
    // other unit types keep 25 m). A unit with low friction would otherwise turn toward its
    // parking position too late and too fast, and loop past it.
    float top_speed = unit->top_speed;
    float braking_meters =
        top_speed * top_speed / (2 * END_BRAKING_FRACTION * unit->unit_type->friction);
    float end_section_meters = fmaxf(END_BLEND_METERS, braking_meters);
    bool is_near_end = anchor_remaining_meters <= end_section_meters;
    bool is_end_section = switches_is_smooth_driving_on && is_near_end && !is_detouring;
    bool is_approaching = is_end_section && maps_is_way_clear(unit, unit->parking_position);
    if (is_approaching) {
        drive->point = unit->parking_position;
        drive->is_rejoining = false;
        drive->is_pursuing = false;
    } else if (is_end_section) {
        drive->is_rejoining = true;
        drive->is_pursuing = false;
    }
    return is_approaching;
}


// `get_preferred_velocity` returns the velocity the unit would drive at without avoidance.
// It drives straight at the parking position or at a rejoin point, and at its slot it moves
// with the anchor plus a correction toward the slot.
static V2 get_preferred_velocity(const Squad *squad, const Unit *unit, const DriveTarget *drive,
                                 V2 forward, V2 to_target, float target_distance,
                                 bool is_approaching, float end_speed) {
    // The target moves with the anchor. The speed limit is therefore the anchor speed plus
    // the speed that still lets the unit brake to the target.
    float friction = unit->unit_type->friction;
    float d_brake = fmaxf(0, target_distance - ARRIVAL_SLACK_METERS);
    float v_brake = sqrtf(2 * ARRIVAL_BRAKING_FRACTION * friction * d_brake);
    float v_max = fminf(unit->top_speed, v_brake + squad->anchor_speed);

    // Pick the velocity for the drive mode, then limit it to `v_max`.
    V2 v;
    if (is_approaching) {
        v = get_velocity_toward(to_target, target_distance, end_speed);
    } else if (drive->is_rejoining) {
        v = get_velocity_toward(to_target, target_distance, v_max);
    } else {
        V2 anchor_motion = mul(forward, squad->anchor_speed);
        V2 correction = mul(to_target, SLOT_GAIN);
        v = add(anchor_motion, correction);
    }
    float s = len(v);        // preferred speed
    if (s > v_max)
        v = mul(v, v_max / s);

    // The pursuit speed is not limited by `v_max`. TODO: confirm why.
    if (drive->is_pursuing)
        v = get_velocity_toward(to_target, target_distance, drive->pursuit_speed);
    return v;
}


// `is_heading_blocked` checks for terrain on the straight line ahead in the drive direction.
// The look distance grows with speed and is never shorter than the unit radius plus a margin.
static bool is_heading_blocked(const Unit *unit, float speed) {
    float d_min = unit->unit_type->radius + BRAKE_LOOK_MARGIN_METERS;
    float look_seconds = formation_get_tuning(unit->unit_type)->brake_look_seconds;
    float d = fmaxf(speed * look_seconds, d_min);        // look distance
    V2 drive_direction = sim_get_drive_direction(unit);
    V2 look_point = add(unit->position, mul(drive_direction, d));
    return !maps_is_way_clear(unit, look_point);
}


// `get_target_speed` turns the avoidance velocity `v_new`, of length `s_new`, into a target
// speed along the drive direction. With `--smoothdriving`, it also slows the unit for
// bends and stops it when terrain lies ahead.
static float get_target_speed(const Squad *squad, const Unit *unit, V2 v_new, float s_new,
                              float speed, bool is_approaching, float end_speed) {
    float target_speed = 0;
    if (s_new > 0)
        target_speed = s_new * sim_get_forward_share(unit, v_new, s_new);
    if (is_approaching)
        target_speed = fminf(target_speed, end_speed);
    if (switches_is_smooth_driving_on) {
        target_speed = limit_speed_for_bend(squad, unit, target_speed);
        if (is_heading_blocked(unit, speed))
            target_speed = 0;
    }
    return target_speed;
}


// The motion that a unit is about to drive this tick, before avoidance.
typedef struct {
    V2 preferred;                 // velocity without avoidance
    V2 to_target;                 // vector from the unit to its drive target
    float target_distance;        // length of `to_target`
    float speed;                  // current speed
    bool is_approaching;          // driving straight to the parking position
    float end_speed;              // speed limit for stopping at the parking position
    bool is_waiting;              // waiting for its slot, without steering at the target
} DriveMotion;


// `drive_with_avoidance` applies avoidance to the preferred motion, sets the throttle, and
// returns the steering value. It also stores the target speed and direction, and
// `formation_compute_teacher_label()` uses them as labels for reversing and forward driving alike.
static float drive_with_avoidance(int unit_index, const Squad *squad, const DriveMotion *motion) {
    Unit *unit = &sim_units[unit_index];
    V2 v_new = apply_avoidance(unit_index, motion->preferred);
    float s_new = len(v_new);        // avoidance speed
    float target_speed = get_target_speed(squad, unit, v_new, s_new, motion->speed,
                                          motion->is_approaching, motion->end_speed);
    mover_accelerate_toward_speed(unit, target_speed, FORM_SPEED_TIME_CONSTANT_SECONDS);

    // Too slow an avoidance velocity gives no direction. The unit then steers at its target,
    // unless it waits.
    unit->target_speed = target_speed;
    unit->target_direction = unit->heading;
    if (s_new > STEER_MIN_SPEED) {
        unit->target_direction = v_new;
        return formation_steer_toward(unit, v_new);
    }
    if (motion->is_waiting)
        return 0;
    if (motion->target_distance > STEER_MIN_DISTANCE_METERS) {
        unit->target_direction = motion->to_target;
        return formation_steer_toward(unit, motion->to_target);
    }
    return 0;
}


// `find_backward_target` picks the lane point a reversing unit drives to: a pursuit point when
// one is in sight, and otherwise a rejoin point searched from `REJOIN_LOOK_METERS` ahead.
static V2 find_backward_target(const Squad *squad, const Unit *unit) {
    V2 target;
    if (find_pursuit_target(squad, unit, &target))
        return target;
    V2 lane_point = formation_get_lane_point(squad, unit, unit->route_progress);
    return find_rejoin_target(squad, unit, lane_point, unit->route_progress + REJOIN_LOOK_METERS);
}


// `steer_backward` drives a reversing unit along its lane to its parking position, without
// keeping its slot. Before it drives, the unit stands and turns until its rear points at the
// target.
static float steer_backward(Unit *unit, const Squad *squad, int unit_index) {
    float speed = len(unit->velocity);
    update_route_progress(squad, unit);
    float own_remaining = squad->route_length - unit->route_progress;
    bool is_near_end = own_remaining <= END_BLEND_METERS;
    bool is_approaching = is_near_end && maps_is_way_clear(unit, unit->parking_position);
    V2 target = unit->parking_position;
    if (!is_approaching)
        target = find_backward_target(squad, unit);
    unit->waypoint = target;
    V2 to_target = sub(target, unit->position);
    float d_target = len(to_target);        // distance to target
    bool is_parked = is_approaching && d_target < END_STOP_REACH_METERS && speed < PARKING_SPEED;
    if (is_parked) {
        unit->is_stopped = true;
        return mover_steer_to(unit, unit->facing);
    }

    // Alignment ends once the rear is within about 18 degrees of the target, and it does not
    // start again here when the target moves.
    if (unit->is_aligning_to_reverse && d_target > 0) {
        float alignment = dot(sim_get_drive_direction(unit), to_target) / d_target;
        unit->is_aligning_to_reverse = alignment < REVERSE_ALIGN_COSINE;
    }
    if (unit->is_aligning_to_reverse) {
        mover_accelerate_toward_speed(unit, 0, FORM_SPEED_TIME_CONSTANT_SECONDS);
        return formation_steer_toward(unit, to_target);
    }

    // Drive at top speed, or at the end speed near the parking position, with avoidance.
    float end_speed = unit->top_speed;
    if (is_approaching)
        end_speed = get_end_speed(unit, to_target, d_target, speed);
    V2 preferred = get_velocity_toward(to_target, d_target, end_speed);
    DriveMotion motion = {
        .preferred = preferred,
        .to_target = to_target,
        .target_distance = d_target,
        .speed = speed,
        .is_approaching = is_approaching,
        .end_speed = end_speed,
        .is_waiting = false,
    };
    return drive_with_avoidance(unit_index, squad, &motion);
}


// `drive_by_hand` is the hand-made formation driver. It sets the unit throttle for one tick
// and returns the steering value. It also stores the target speed and direction, and
// `formation_compute_teacher_label()` uses them as training labels for the neural driver.
static float drive_by_hand(int unit_index) {
    Unit *unit = &sim_units[unit_index];
    const Squad *squad = &sim_squads[unit->squad_index];
    if (unit->is_reversing)
        return steer_backward(unit, squad, unit_index);

    // Choose the target: slot, rejoin point, or pursuit point.
    float speed = len(unit->velocity);
    float anchor_remaining_meters = squad->route_length - squad->anchor_distance;
    V2 forward;
    V2 slot = formation_get_target_slot(squad, unit, &forward);
    float slot_distance = formation_get_slot_distance(squad, unit);
    update_route_progress(squad, unit);
    DriveTarget drive =
        choose_drive_target(squad, unit, slot, slot_distance, anchor_remaining_meters);

    // A detour around terrain or the parking position near the route end replaces the target.
    bool is_detouring = false;
    if (switches_is_smooth_route_on)
        is_detouring = formation_follow_detour(squad, unit, slot, slot_distance, &drive.point);
    if (is_detouring) {
        drive.is_rejoining = true;
        drive.is_pursuing = false;
    }
    bool is_approaching = apply_end_section(unit, anchor_remaining_meters, is_detouring, &drive);
    unit->waypoint = drive.point;
    V2 to_target = sub(drive.point, unit->position);
    float d_target = len(to_target);        // distance to target

    // Park once the anchor has reached the route end and the unit is slow at its target.
    float end_distance = squad->route_length - ROUTE_END_EPSILON_METERS;
    bool is_anchor_at_end = squad->anchor_distance >= end_distance;
    float parking_reach = is_approaching ? END_STOP_REACH_METERS : unit->reach;
    bool is_slow_at_target = d_target < parking_reach && speed < PARKING_SPEED;
    bool is_on_parking_position = !is_detouring && is_slow_at_target;
    if (is_anchor_at_end && is_on_parking_position) {
        unit->is_stopped = true;
        unit->target_speed = 0;
        unit->target_direction = unit->facing;
        return mover_steer_to(unit, unit->facing);
    }

    // Compute the preferred velocity. A unit ahead of its slot waits in place.
    float end_speed = unit->top_speed;
    if (is_approaching)
        end_speed = get_end_speed(unit, to_target, d_target, speed);
    V2 preferred = get_preferred_velocity(squad, unit, &drive, forward, to_target, d_target,
                                          is_approaching, end_speed);
    bool is_before_end_blend = anchor_remaining_meters > END_BLEND_METERS;
    bool is_driving_at_slot = is_before_end_blend && !drive.is_rejoining && !drive.is_pursuing;
    bool is_waiting = is_waiting_ahead(unit, forward, to_target, preferred, is_driving_at_slot);
    if (is_waiting)
        preferred = v2(0, 0);

    // Drive along the preferred velocity with avoidance.
    DriveMotion motion = {
        .preferred = preferred,
        .to_target = to_target,
        .target_distance = d_target,
        .speed = speed,
        .is_approaching = is_approaching,
        .end_speed = end_speed,
        .is_waiting = is_waiting,
    };
    return drive_with_avoidance(unit_index, squad, &motion);
}


// `formation_compute_teacher_label` writes the training labels for one unit: the share of top
// speed in `label[0]`, and the turn to the target direction over `PI` in `label[1]`. It runs
// `drive_by_hand()` on the unit and then restores the unit to leave this tick unchanged.
void formation_compute_teacher_label(int unit_index, float *label) {
    Unit saved = sim_units[unit_index];
    drive_by_hand(unit_index);
    const Unit *unit = &sim_units[unit_index];
    float share = 0;
    if (unit->top_speed > 0)
        share = unit->target_speed / unit->top_speed;

    // Angles are measured from the +y axis toward +x, like `angle`; the neural driver
    // decodes its outputs with the same convention. In map view, with north up:
    //
    //        +y (north)
    //         ^    / direction
    //         |   /
    //         |  /  angle, clockwise
    //         | /
    //         o------> +x (east)
    //
    V2 direction = unit->target_direction;
    float direction_angle = atan2f(direction.x, direction.y);
    float turn = remainderf(direction_angle - unit->angle, 2 * PI);
    label[0] = clamp_float(share, 0, 1);
    label[1] = clamp_float(turn / PI, -1, 1);
    sim_units[unit_index] = saved;
}


// `advance_mod_state` runs `drive_by_hand()` while the neural driver drives, and keeps only
// the hand-made driver memory: route progress, detour, progress check, and avoidance timers.
// Otherwise, `formation_compute_teacher_label()` would compute labels from memory that never
// updates.
static void advance_mod_state(int unit_index) {
    Unit saved = sim_units[unit_index];
    drive_by_hand(unit_index);
    const Unit *driven = &sim_units[unit_index];
    saved.route_progress = driven->route_progress;
    memcpy(saved.detour, driven->detour, sizeof saved.detour);
    saved.detour_count = driven->detour_count;
    saved.detour_index = driven->detour_index;
    saved.detour_seconds = driven->detour_seconds;
    saved.progress_check_position = driven->progress_check_position;
    saved.progress_check_seconds = driven->progress_check_seconds;
    saved.orca_wait_seconds = driven->orca_wait_seconds;
    saved.avoidance_off_seconds = driven->avoidance_off_seconds;
    sim_units[unit_index] = saved;
}


// `formation_steer_member` steers a moving squad member for one tick and returns the steering
// value. The hand-made driver drives unless neural pathing is active. In the teacher-drives
// mode, it still drives and the neural inputs and labels are recorded.
float formation_steer_member(int unit_index) {
    if (!neural_is_pathing_active())
        return drive_by_hand(unit_index);
    if (neural_teacher_mode == NEURAL_TEACHER_DRIVES) {
        neural_record_teacher_decision(unit_index);
        return drive_by_hand(unit_index);
    }
    if (neural_teacher_mode == NEURAL_TEACHER_LABELS)
        advance_mod_state(unit_index);
    return neural_drive_with_pathing(unit_index);
}
