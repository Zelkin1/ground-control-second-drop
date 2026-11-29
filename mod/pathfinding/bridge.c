// Connects the game to the formation movement code, which the simulator shares (sim.h). The
// game hooks call the `note_*` functions, and the bridge copies the game squads and their
// ground units into `squads` and `units`. Once per game frame, `begin_frame()` starts and
// updates the formations; `tick_formation_mover()` then moves each formation member in place
// of the game.
//
// The offsets and addresses below are fields and functions of the game executable, found by
// reverse engineering it.

#include <string.h>
#include <windows.h>

#include "mod.h"
#include "game_entity.h"
#include "sim.h"
#include "formation.h"
#include "neural.h"

// Offset of the entity angle, then offsets in the game unit type object.
#define ENTITY_ANGLE 0x1c
#define TYPE_FORCE 0x70                  // faction of the unit type (one byte)
#define TYPE_ACCELERATION 0x94
#define TYPE_FRICTION 0x98
#define TYPE_TOP_SPEED 0x9c
#define TYPE_TURN_RATE 0xa4
#define TYPE_TERRAIN_CLASS 0xb0          // highest grid cell value the unit can drive over
#define TYPE_CLOSE_RANGE 0xc0

// Offsets in the game mover object, which moves one entity.
#define MOVER_HEADING_X 0x18
#define MOVER_HEADING_Y 0x1c
#define MOVER_TOP_SPEED 0x40
#define MOVER_BASE_TOP_SPEED 0x44
#define MOVER_ACCELERATION 0x48
#define MOVER_TARGET 0x50                // entity the mover chases, or NULL
#define MOVER_STOPPED 0x54
#define MOVER_FACING_X 0x60
#define MOVER_FACING_Y 0x64
#define MOVER_AVOID_COUNTER 0x98         // ticks left of the current base game avoidance (int)
// Slots in the mover vtable.
#define MOVER_FRICTION_SLOT 1
#define MOVER_INTEGRATE_SLOT 2
#define MOVER_TURN_SLOT 3

// Offsets in the game squad object, and values of its state field.
#define SQUAD_PARKING_LIST 0x28          // list of final parking positions, one per member
#define SQUAD_STATE 0x30
#define SQUAD_FORMATION_TYPE 0x91
#define SQUAD_FACING_X 0x94
#define SQUAD_FACING_Y 0x98
#define GAME_SQUAD_MOVING 1
#define GAME_SQUAD_SEARCHING 13          // the squad searches its route

// Offsets in the game linked lists of points: the list holds a pointer to its first node, and
// each node holds a point and a pointer to the next node.
#define LIST_HEAD 0x00
#define NODE_X 0x00
#define NODE_Y 0x04
#define NODE_NEXT 0x08

// Game globals and functions.
#define GAME_FRAME_SECONDS_ADDRESS 0x82f5cc       // length of the current game frame (float)
#define GAME_TIMING_ADDRESS 0x6a8094              // pointer to the game timing object
#define TIMING_CLOCK 0x198                        // game clock in seconds (double) in that object
#define APPLY_PENDING_VELOCITY_ADDRESS 0x50ee80   // replaces the mover velocity by the pending one
#define HOVER_MOVER_TICK_ADDRESS 0x513f50         // tick in the hover mover vtable (0x61353c)
#define HOVER_MOVER_TICK_STOLEN_BYTES 6           // sub esp,8; push esi; mov esi,ecx
#define AI_SQUAD_VTABLE 0x613304                  // vtable of computer squads
#define STOP_MOVER_ADDRESS 0x50e690               // stops a mover at a given point

// Values of `Unit::team`.
#define PLAYER_SIDE 0
#define COMPUTER_SIDE 1

// The re-route search gets the expansions of a full game search, which fails after 500
// expansions (`MAX_EXPANSIONS` in path_search.c), and ends on the destination itself.
#define REROUTE_SEARCH_BUDGET 500
#define REROUTE_SEARCH_TOLERANCE_METERS 0.0f
#define REPEATED_ORDER_METERS 1.0f             // closer destinations repeat the current order

#define MAX_UNIT_TYPES 128                     // most unit types that the bridge keeps
#define MISSION_UPDATE_MILLISECONDS 1000       // a mission runs if squads updated this recently
#define TELEPORT_LOG_INTERVAL_SECONDS 1.0f

// Game functions use the `thiscall` convention, with the object in `ecx`.
typedef void(THISCALL *MoverFunction)(void *mover);
typedef void(THISCALL *TurnFunction)(void *mover, float steering);
typedef void(THISCALL *StopMoverFunction)(void *mover, const void *point);

// Links a game squad to the simulator squad with the same index in `squads`.
typedef struct {
    void *squad_object;          // game squad, or NULL for a free slot
    bool was_updated;            // the game updated the squad since the frame began
    bool is_forming;             // the mod moves the members in formation
    bool has_new_route;          // `note_route()` stored a route for the next frame
    bool has_logged_repeat;      // the current repeated order was already logged
    bool is_reverse_pending;     // the next formation drives in reverse
    bool is_refilled;            // a member joined the squad after the last formation set-up
} SquadSlot;

// State shared with the formation code, declared in sim.h.
Unit units[MAX_UNITS];
Squad squads[MAX_SQUADS];
int unit_count;
int squad_count;
float now_seconds;
float path_points[2 * MAX_WAYPOINTS];
int avoid_mode = AVOID_COORD;
float tick_seconds;

static SquadSlot squad_slots[MAX_SQUADS];
static void *unit_entities[MAX_UNITS];           // game entity of each unit in `units`
// Buffers for building a new layout of `units` and `unit_entities`.
static Unit laid_out_units[MAX_UNITS];
static void *laid_out_entities[MAX_UNITS];
// Unit types already read, with the game type object of each.
static UnitType unit_types[MAX_UNIT_TYPES];
static const void *unit_type_objects[MAX_UNIT_TYPES];
static int unit_type_count;
// Formation set-ups sent to the worker threads during the current frame.
static ThreadedSetUp frame_set_ups[MAX_SQUADS];
static int frame_set_up_count;
static double last_clock_seconds = -1;           // -1 until the first frame of a map
static bool is_mod_on = true;
static DWORD last_squad_update_ticks;            // `GetTickCount()` value, 0 before any update
static float last_teleport_log_seconds = -TELEPORT_LOG_INTERVAL_SECONDS;
static MoverFunction original_hover_tick;        // game hover tick, NULL if the hook failed


// `get_vtable_function` returns the function in slot `slot_index` of the vtable of a game
// object. The vtable pointer is the first field of the object.
static void *get_vtable_function(const void *object, int slot_index) {
    void **vtable = read_pointer(object, 0);
    return vtable[slot_index];
}


// `start_bridge` allocates the lane buffers when the core DLL loads.
void start_bridge(void) {
    allocate_lanes();
    if (is_neural_pathing_on)
        write_log("neural pathing: not in the mod yet, hand-made pathfinding stays");
}


// `find_unit_type` returns the simulator unit type for a game type object. It reads the type
// from the game the first time and keeps it for later calls.
static const UnitType *find_unit_type(const void *type_object) {
    for (int type_index = 0; type_index < unit_type_count; type_index++) {
        if (unit_type_objects[type_index] == type_object)
            return &unit_types[type_index];
    }

    // With a full table, the new type replaces the last one. Units that still point to the
    // last entry would then use the new values. TODO: confirm this cannot happen in a mission.
    if (unit_type_count < MAX_UNIT_TYPES)
        unit_type_count++;
    int type_index = unit_type_count - 1;
    int force = read_byte(type_object, TYPE_FORCE);
    unit_type_objects[type_index] = type_object;
    // The force byte is 0 for Crayven, 1 for Wrath, and 2 for Phoenix; any other value counts
    // as Crayven. The squad size is not read from the game. TODO: confirm why.
    unit_types[type_index] = (UnitType){
        .name = "game unit",
        .radius = read_float(type_object, TYPE_RADIUS),
        .top_speed = read_float(type_object, TYPE_TOP_SPEED),
        .acceleration = read_float(type_object, TYPE_ACCELERATION),
        .friction = read_float(type_object, TYPE_FRICTION),
        .turn_rate = read_float(type_object, TYPE_TURN_RATE),
        .close_range = read_float(type_object, TYPE_CLOSE_RANGE),
        .terrain_class = read_byte(type_object, TYPE_TERRAIN_CLASS),
        .units_per_squad = 0,
        .faction = force < FACTION_COUNT ? force : FACTION_CRAYVEN,
    };
    return &unit_types[type_index];
}


// `is_ground_entity` tells whether a squad member is a unit that the formation code moves: it
// has a mover, has no carrier, and is not an aircraft. Aircraft keep the game movement and do
// not block ground units.
static bool is_ground_entity(const void *entity) {
    // A unit inside an APC would block the APC, which could then never leave it behind, and
    // the avoidance would push the APC away from it in a fixed direction.
    if (!read_pointer(entity, ENTITY_MOVER) || read_pointer(entity, ENTITY_CARRIER))
        return false;
    const void *type_object = read_pointer(entity, ENTITY_TYPE);
    return read_byte(type_object, TYPE_TERRAIN_CLASS) != GC_AIRCRAFT_TERRAIN_CLASS;
}


// `find_squad_slot` returns the slot of a game squad, or -1 when it has none. With NULL, it
// returns the first free slot.
static int find_squad_slot(const void *squad_object) {
    for (int slot_index = 0; slot_index < MAX_SQUADS; slot_index++) {
        if (squad_slots[slot_index].squad_object == squad_object)
            return slot_index;
    }
    return -1;
}


// `add_squad_slot` gives a new game squad a free slot and resets the simulator squad of that
// slot. It returns the slot, or -1 when all slots are in use.
static int add_squad_slot(void *squad_object) {
    int slot_index = find_squad_slot(NULL);
    if (slot_index < 0)
        return -1;
    squad_slots[slot_index] = (SquadSlot){
        .squad_object = squad_object,
        .was_updated = false,
        .is_forming = false,
        .has_new_route = false,
        .has_logged_repeat = false,
        .is_reverse_pending = false,
    };

    // The simulator squad starts empty and idle; `lay_out_units()` adds its members.
    Squad *squad = &squads[slot_index];
    memset(squad, 0, sizeof *squad);
    squad->squad_index = slot_index;
    squad->state = SQUAD_IDLE;
    write_log("squad %d: team %d", slot_index, read_byte(squad_object, SQUAD_TEAM));
    return slot_index;
}


// `find_unit_index` returns the index in `units` of a game entity, or -1 when the entity is not
// a laid out unit.
static int find_unit_index(const void *entity) {
    for (int unit_index = 0; unit_index < unit_count; unit_index++) {
        if (unit_entities[unit_index] == entity)
            return unit_index;
    }
    return -1;
}


// `free_squad_slot` releases a slot and leaves its simulator squad idle and empty.
static void free_squad_slot(int slot_index) {
    squad_slots[slot_index].squad_object = NULL;
    squad_slots[slot_index].is_forming = false;
    squad_slots[slot_index].has_new_route = false;
    squads[slot_index].state = SQUAD_IDLE;
    squads[slot_index].unit_count = 0;
}


// `free_stale_slots` frees the slots of squads that the game did not update during the last
// frame: they were destroyed, or the mission ended. `note_squad_destroyed()` also frees the
// slot of a destroyed squad at once.
static void free_stale_slots(void) {
    for (int slot_index = 0; slot_index < MAX_SQUADS; slot_index++) {
        SquadSlot *slot = &squad_slots[slot_index];
        if (!slot->squad_object || slot->was_updated)
            continue;
        free_squad_slot(slot_index);
    }
}


// `list_laid_out_entities` lists the ground members of all squads in `laid_out_entities`, slot
// by slot, which keeps the members of each squad together. It sets the first unit and count of
// each squad, and `squad_count` to one past the last used slot. It returns the entity count.
static int list_laid_out_entities(void) {
    int laid_out_count = 0;
    squad_count = 0;
    for (int slot_index = 0; slot_index < MAX_SQUADS; slot_index++) {
        Squad *squad = &squads[slot_index];
        squad->first_unit_index = laid_out_count;
        squad->unit_count = 0;
        const void *squad_object = squad_slots[slot_index].squad_object;
        if (!squad_object)
            continue;
        squad_count = slot_index + 1;

        // Members that do not fit are left out, and the game keeps moving them.
        int member_count;
        void **members = get_members(squad_object, &member_count);
        for (int member_index = 0; member_index < member_count; member_index++) {
            void *entity = members[member_index];
            bool has_room = laid_out_count < MAX_UNITS && squad->unit_count < MAX_MEMBERS;
            if (!has_room || !is_ground_entity(entity))
                continue;
            laid_out_entities[laid_out_count] = entity;
            laid_out_count++;
            squad->unit_count++;
        }
    }
    return laid_out_count;
}


// `is_computer_squad` tells computer squads from player squads by their vtable.
static bool is_computer_squad(const void *squad_object) {
    return read_pointer(squad_object, 0) == (void *)AI_SQUAD_VTABLE;
}


// `find_player_team` returns the team of the first player squad, or NULL when there is none.
static const void *find_player_team(void) {
    for (int slot_index = 0; slot_index < squad_count; slot_index++) {
        const void *squad_object = squad_slots[slot_index].squad_object;
        if (squad_object && !is_computer_squad(squad_object))
            return get_squad_team(squad_object);
    }
    return NULL;
}


// `get_squad_side` returns `PLAYER_SIDE` for squads allied to the player team, and
// `COMPUTER_SIDE` for the others. Without a player team, the squad vtable decides the side.
static int get_squad_side(const void *squad_object, const void *player_team) {
    if (!player_team)
        return is_computer_squad(squad_object) ? COMPUTER_SIDE : PLAYER_SIDE;
    IsAlliedTeamFunction is_allied_team = (IsAlliedTeamFunction)IS_ALLIED_TEAM_ADDRESS;
    bool is_allied = is_allied_team(get_squad_team(squad_object), player_team) != 0;
    return is_allied ? PLAYER_SIDE : COMPUTER_SIDE;
}


// `read_unit_state` copies the position and movement state of a game entity and its mover into
// `unit`.
static void read_unit_state(Unit *unit, const void *entity) {
    const void *mover = read_pointer(entity, ENTITY_MOVER);
    unit->unit_type = find_unit_type(read_pointer(entity, ENTITY_TYPE));
    unit->position = v2(read_float(entity, ENTITY_X), read_float(entity, ENTITY_Y));
    unit->angle = read_float(entity, ENTITY_ANGLE);
    unit->heading = v2(read_float(mover, MOVER_HEADING_X), read_float(mover, MOVER_HEADING_Y));
    unit->velocity = v2(read_float(mover, MOVER_VELOCITY_X), read_float(mover, MOVER_VELOCITY_Y));
    unit->base_top_speed = read_float(mover, MOVER_BASE_TOP_SPEED);
    unit->top_speed = read_float(mover, MOVER_TOP_SPEED);
    unit->acceleration = read_float(mover, MOVER_ACCELERATION);
    limit_reverse_speed(unit);
}


// `start_unit` sets up a unit that is new to the layout: it stands stopped, and its start,
// parking position, and waypoint are where it stands.
static void start_unit(Unit *unit, const void *entity) {
    memset(unit, 0, sizeof *unit);
    read_unit_state(unit, entity);
    unit->start_position = unit->position;
    unit->parking_position = unit->position;
    unit->previous_angle = unit->angle;
    unit->waypoint = unit->position;
    unit->reach = STOP_REACH_METERS;
    unit->reach_last = STOP_REACH_METERS;
    unit->reach_mid = MID_REACH_METERS;
    unit->is_stopped = true;
    unit->blocker_index = NO_BLOCKER;
    unit->target_unit_index = NO_TARGET_UNIT;
    unit->wait_seconds = WAIT_TIMER_AT_ORDER_SECONDS;
}


// `lay_out_units` rebuilds `units` in squad order when the game squads gained, lost, or
// reordered ground members. Units already laid out keep their state at their new index.
static void lay_out_units(void) {
    int laid_out_count = list_laid_out_entities();
    size_t entity_bytes = (size_t)laid_out_count * sizeof(void *);
    bool is_same_count = laid_out_count == unit_count;
    if (is_same_count && memcmp(laid_out_entities, unit_entities, entity_bytes) == 0)
        return;

    // The new layout is built in separate buffers. Otherwise, copying a unit could overwrite
    // the state of another unit that has not moved to its new index yet.
    for (int unit_index = 0; unit_index < laid_out_count; unit_index++) {
        int old_index = find_unit_index(laid_out_entities[unit_index]);
        Unit *unit = &laid_out_units[unit_index];
        if (old_index >= 0) {
            *unit = units[old_index];
            continue;
        }
        start_unit(unit, laid_out_entities[unit_index]);
    }
    memcpy(units, laid_out_units, (size_t)laid_out_count * sizeof(Unit));
    memcpy(unit_entities, laid_out_entities, entity_bytes);
    unit_count = laid_out_count;
}


// `stop_forming` gives a squad back to the game: its units stop reversing and the squad becomes
// idle. `game_state` is only logged.
static void stop_forming(int slot_index, int game_state) {
    Squad *squad = &squads[slot_index];
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++)
        units[unit_index].is_reversing = false;
    squad_slots[slot_index].is_forming = false;
    squad->state = SQUAD_IDLE;
    write_log("t %.1f squad %d: formation following ends (game state %d)", last_clock_seconds,
              slot_index, game_state);
}


// `find_target_unit_index` returns the unit that a mover chases, or `NO_TARGET_UNIT` when the
// mover has no target or the target is not a laid out unit.
static int find_target_unit_index(const void *mover) {
    const void *target = read_pointer(mover, MOVER_TARGET);
    if (!target)
        return NO_TARGET_UNIT;
    int unit_index = find_unit_index(target);
    return unit_index >= 0 ? unit_index : NO_TARGET_UNIT;
}


// `read_game_state` copies the side, unit states, and formation type of each squad from the
// game. It ends the formations that the game no longer moves, then lets the moving squads
// reroute around the squads that just parked.
static void read_game_state(void) {
    bool is_newly_parked[MAX_SQUADS] = {false};
    const void *player_team = find_player_team();
    for (int slot_index = 0; slot_index < squad_count; slot_index++) {
        SquadSlot *slot = &squad_slots[slot_index];
        Squad *squad = &squads[slot_index];
        if (!slot->squad_object)
            continue;
        int side = get_squad_side(slot->squad_object, player_team);
        int end_index = squad->first_unit_index + squad->unit_count;
        for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
            Unit *unit = &units[unit_index];
            const void *entity = unit_entities[unit_index];
            const void *mover = read_pointer(entity, ENTITY_MOVER);
            read_unit_state(unit, entity);
            unit->squad_index = slot_index;
            unit->team = side;
            unit->target_unit_index = find_target_unit_index(mover);
            // In formation, the formation code sets `is_stopped` and `facing`; reading them
            // from the game would undo its changes. TODO: confirm.
            if (slot->is_forming)
                continue;
            unit->is_stopped = read_byte(mover, MOVER_STOPPED) != 0;
            unit->facing = v2(read_float(mover, MOVER_FACING_X),
                              read_float(mover, MOVER_FACING_Y));
        }

        // The formation ends when the mod is off, the game no longer moves the squad, or the
        // squad has no ground members left. While the game searches a new route, the current
        // formation goes on.
        if (squad->unit_count > 0)
            squad->unit_type = units[squad->first_unit_index].unit_type;
        squad->formation_type = read_byte(slot->squad_object, SQUAD_FORMATION_TYPE);
        int game_state = read_int(slot->squad_object, SQUAD_STATE);
        bool is_moved_by_game = game_state == GAME_SQUAD_MOVING;
        is_moved_by_game = is_moved_by_game || game_state == GAME_SQUAD_SEARCHING;
        bool has_members = squad->unit_count > 0;
        if (slot->is_forming && !(is_mod_on && is_moved_by_game && has_members)) {
            stop_forming(slot_index, game_state);
            is_newly_parked[slot_index] = has_members;
        }
    }

    // The moving squads reroute around each squad that has just parked, as the simulator does
    // at an arrival. The reroutes wait until every unit has its position of this frame.
    if (!is_mod_on)
        return;
    for (int slot_index = 0; slot_index < squad_count; slot_index++) {
        if (is_newly_parked[slot_index])
            reroute_around_parked(&squads[slot_index]);
    }
}


// `read_parking_positions` copies up to `max_count` final parking positions of a game squad
// into `parking_positions`, as x and y pairs, and returns their count.
static int read_parking_positions(const void *squad_object, float *parking_positions,
                                  int max_count) {
    const void *list = read_pointer(squad_object, SQUAD_PARKING_LIST);
    if (!list)
        return 0;
    int count = 0;
    const void *node = read_pointer(list, LIST_HEAD);
    while (node && count < max_count) {
        parking_positions[2 * count] = read_float(node, NODE_X);
        parking_positions[2 * count + 1] = read_float(node, NODE_Y);
        count++;
        node = read_pointer(node, NODE_NEXT);
    }
    return count;
}


// `is_any_member_chasing` tells whether a game mover of the squad has a target entity.
static bool is_any_member_chasing(const Squad *squad) {
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index; unit_index < end_index; unit_index++) {
        const void *mover = read_pointer(unit_entities[unit_index], ENTITY_MOVER);
        if (read_pointer(mover, MOVER_TARGET))
            return true;
    }
    return false;
}


// `find_front_unit_index` returns the squad unit closest to `destination`.
static int find_front_unit_index(const Squad *squad, V2 destination) {
    int front_index = squad->first_unit_index;
    float best_distance_squared = length_squared(sub(units[front_index].position, destination));
    int end_index = squad->first_unit_index + squad->unit_count;
    for (int unit_index = squad->first_unit_index + 1; unit_index < end_index; unit_index++) {
        float distance_squared = length_squared(sub(units[unit_index].position, destination));
        if (distance_squared < best_distance_squared) {
            best_distance_squared = distance_squared;
            front_index = unit_index;
        }
    }
    return front_index;
}


// Last route that the game gave each squad, stored by `note_route()` and used by
// `start_formation()`. It ends at the destination; `set_up_squad_route()` adds the start.
static V2 new_routes[MAX_SQUADS][MAX_WAYPOINTS];
static int new_route_counts[MAX_SQUADS];


// `get_order_source` names who gave a squad its orders, for the log.
static const char *get_order_source(const void *squad_object) {
    return is_computer_squad(squad_object) ? "computer" : "player";
}


// `find_game_movement_reason` returns why the game, not the formation code, should move a squad
// after a new order, or NULL when the formation code can move it. The text goes to the log.
static const char *find_game_movement_reason(int slot_index, int parking_count) {
    const Squad *squad = &squads[slot_index];
    int game_state = read_int(squad_slots[slot_index].squad_object, SQUAD_STATE);
    if (!is_mod_on)
        return "mod off";
    if (game_state != GAME_SQUAD_MOVING)
        return "squad not moving";
    if (squad->unit_count == 0)
        return "no ground members";
    if (is_any_member_chasing(squad))
        return "target entity (attack or APC boarding)";
    if (parking_count != squad->unit_count || new_route_counts[slot_index] == 0)
        return "final parking positions do not match the members";
    return NULL;
}


// `set_up_squad_route` gives a squad a route from its front unit through `route_points`, then
// sets up the formation on it. With `is_threaded`, a worker thread smooths the route, and
// `finish_frame_set_ups()` completes the set-up later in the frame.
static void set_up_squad_route(Squad *squad, const V2 *route_points, int point_count,
                               float *parking_positions, bool is_threaded) {
    V2 destination = route_points[point_count - 1];
    int front_index = find_front_unit_index(squad, destination);
    squad->start_position = units[front_index].position;
    squad->destination = destination;
    squad->route[0] = squad->start_position;
    memcpy(&squad->route[1], route_points, (size_t)point_count * sizeof(V2));
    squad->route_count = point_count + 1;

    // Switches that move parking positions away from parked units: all positions together, or
    // each overlapping position on its own.
    if (is_whole_parked_on)
        shift_parking_positions(squad, parking_positions);
    if (is_free_parking_on)
        free_parking_positions(squad, parking_positions);

    // The worker thread reads copies of the parking positions and facing. The caller's
    // `parking_positions` array would be gone by the time the thread runs.
    if (is_threaded) {
        size_t parking_bytes = (size_t)squad->unit_count * 2 * sizeof(float);
        memcpy(squad->set_up_parking_positions, parking_positions, parking_bytes);
        squad->set_up_facing = squad->facing;
        submit_threaded_smoothing(&frame_set_ups[frame_set_up_count], squad);
        frame_set_up_count++;
        return;
    }

    // Parked units are marked as blocked cells in the grid during the set-up only.
    stamp_parked(squad, squad->start_position, squad->destination);
    set_up_formation(squad, parking_positions, squad->facing);
    unstamp_parked();
}


// `finish_frame_set_ups` waits for the worker threads and completes the formation set-ups that
// `set_up_squad_route()` sent to them during this frame.
static void finish_frame_set_ups(void) {
    if (frame_set_up_count == 0)
        return;
    wait_for_jobs();
    for (int set_up_index = 0; set_up_index < frame_set_up_count; set_up_index++)
        finish_threaded_set_up(&frame_set_ups[set_up_index]);
    frame_set_up_count = 0;
}


// `search_route_around_parked` runs the game path search from the front unit of a squad to
// `destination`, with parked units blocking the grid. It writes the route to `route_points`,
// at most `MAX_WAYPOINTS - 1` points, and returns their count, or 0 when no path was found.
static int search_route_around_parked(const Squad *squad, V2 destination, V2 *route_points) {
    const Unit *front = &units[find_front_unit_index(squad, destination)];
    GcRequest search;
    gc_init_request(&search);
    bool is_found = search_path(front, destination, REROUTE_SEARCH_TOLERANCE_METERS,
                                REROUTE_SEARCH_BUDGET, &search);
    int point_count = 0;
    if (is_found)
        point_count = gc_get_path(&search, path_points, MAX_WAYPOINTS - 1);
    gc_free_request(&search);
    for (int point_index = 0; point_index < point_count; point_index++)
        route_points[point_index] = get_pair_point(path_points, point_index);
    return point_count;
}


// `take_route_around_parked` replaces the route that the game gave a squad with a route around
// parked units, when the switch is on and a path exists. The game destination stays the end.
static void take_route_around_parked(int slot_index) {
    int count = new_route_counts[slot_index];
    if (!is_avoid_parked_on || count == 0)
        return;
    V2 destination = new_routes[slot_index][count - 1];
    V2 route_points[MAX_WAYPOINTS];
    int point_count = search_route_around_parked(&squads[slot_index], destination, route_points);
    if (point_count == 0)
        return;

    // The order point stays the last route point, as in the game route.
    route_points[point_count - 1] = destination;
    memcpy(new_routes[slot_index], route_points, (size_t)point_count * sizeof(V2));
    new_route_counts[slot_index] = point_count;
}


// `start_formation` handles the new route of a squad: the formation code takes over the squad,
// unless `find_game_movement_reason()` leaves it to the game.
static void start_formation(int slot_index) {
    SquadSlot *slot = &squad_slots[slot_index];
    Squad *squad = &squads[slot_index];
    slot->has_new_route = false;
    squad->is_reverse_order = slot->is_reverse_pending;
    slot->is_reverse_pending = false;

    // The game keeps moving the squad when the formation code cannot take it over.
    float parking_positions[2 * MAX_MEMBERS];
    int parking_count = read_parking_positions(slot->squad_object, parking_positions,
                                               MAX_MEMBERS);

    const char *source = get_order_source(slot->squad_object);
    const char *game_movement_reason = find_game_movement_reason(slot_index, parking_count);
    if (game_movement_reason) {
        int game_state = read_int(slot->squad_object, SQUAD_STATE);
        write_log("t %.1f order: squad %d (%s), game movement: %s (game state %d)",
                  last_clock_seconds, slot_index, source, game_movement_reason, game_state);
        return;
    }

    // A new order clears the avoidance, yield, and pass trial state left from the last order.
    // The squad can then try a pass at once, without waiting for the pass retry interval.
    squad->is_rerouting = false;
    squad->is_settled = false;
    memset(squad->is_avoiding_parking, 0, sizeof squad->is_avoiding_parking);
    memset(squad->is_avoiding_moving, 0, sizeof squad->is_avoiding_moving);
    for (int passing_squad_index = 0; passing_squad_index < MAX_SQUADS; passing_squad_index++)
        squad->last_yield_seconds[passing_squad_index] = -LARGE_VALUE;
    squad->last_pass_trial_seconds = -LARGE_VALUE;
    squad->is_move_ahead_reroute = false;
    squad->yield_speed_cap = NO_LIMIT;
    squad->yield_to_index = NO_SQUAD;
    squad->facing = v2(read_float(slot->squad_object, SQUAD_FACING_X),
                       read_float(slot->squad_object, SQUAD_FACING_Y));

    // Only route smoothing runs on worker threads; without it, the set-up stays on this thread.
    take_route_around_parked(slot_index);
    bool is_threaded = is_set_up_threads_on && is_smooth_on;
    set_up_squad_route(squad, new_routes[slot_index], new_route_counts[slot_index],
                       parking_positions, is_threaded);
    squad->state = SQUAD_MOVING;
    slot->is_forming = true;
    slot->is_refilled = false;
}


// `start_route_search` gives a moving squad a new route around parked units to its current
// destination. Unlike the simulator, which spreads this search over ticks, it searches at once.
// The squad keeps its route when the parking positions do not match its members or no path
// exists.
void start_route_search(Squad *squad) {
    note_reroute_anchor(squad);
    int slot_index = squad->squad_index;
    float parking_positions[2 * MAX_MEMBERS];
    int parking_count = read_parking_positions(squad_slots[slot_index].squad_object,
                                               parking_positions, MAX_MEMBERS);
    if (parking_count != squad->unit_count)
        return;

    V2 route_points[MAX_WAYPOINTS];
    int point_count = search_route_around_parked(squad, squad->destination, route_points);
    if (point_count == 0) {
        squad->is_move_ahead_reroute = false;
        write_log("t %.1f re-route: squad %d found no path, keeps its route", last_clock_seconds,
                  slot_index);
        return;
    }

    // The new route is set up on this thread. TODO: confirm why no worker thread is used.
    set_up_squad_route(squad, route_points, point_count, parking_positions, false);
    squad->is_move_ahead_reroute = false;
}


static void check_stamp_leaks(void) {
    int nested_count = take_nested_stamp_count();
    if (nested_count > 0)
        write_log("t %.1f stamp leak: %d stamp calls replaced stamps that were still in the grid",
                  last_clock_seconds, nested_count);

    // WHY: stamps left in the game grid would block the line of sight of the game's aiming.
    int left_count = get_stamped_cell_count();
    if (left_count > 0) {
        write_log("t %.1f stamp leak: %d stamped cells were still in the grid, restored",
                  last_clock_seconds, left_count);
        unstamp_parked();
    }
}


// `begin_frame` updates the simulator state once per game frame, before any formation member
// moves: it reads the game squads, starts the formations for new routes, and advances the
// formations of the moving squads.
static void begin_frame(void) {
    tick_seconds = *(const float *)GAME_FRAME_SECONDS_ADDRESS;
    now_seconds += tick_seconds;
    check_stamp_leaks();
    count_neural_frame();
    free_stale_slots();
    lay_out_units();
    read_game_state();

    // All new formations are set up before the squads are coordinated with each other.
    for (int slot_index = 0; slot_index < squad_count; slot_index++) {
        if (squad_slots[slot_index].has_new_route)
            start_formation(slot_index);
    }
    finish_frame_set_ups();

    // `was_updated` is cleared for every used slot; `note_squad_update()` sets it again for the
    // squads that the game still updates during this frame.
    coordinate_squads();
    for (int slot_index = 0; slot_index < squad_count; slot_index++) {
        if (squad_slots[slot_index].is_forming) {
            Squad *squad = &squads[slot_index];
            advance_anchor(squad);
            update_settled(squad);
            avoid_parking_ahead(squad);
            avoid_moving_ahead(squad);
        }

        squad_slots[slot_index].was_updated = false;
    }
}


// `begin_frame_if_new` calls `begin_frame()` on the first hook call of each game frame, which
// it detects by a change of the game clock. Without a timing object, nothing happens.
static void begin_frame_if_new(void) {
    const void *timing = *(void *const *)GAME_TIMING_ADDRESS;
    if (!timing)
        return;
    double clock_seconds = read_double(timing, TIMING_CLOCK);
    if (clock_seconds == last_clock_seconds)
        return;
    last_clock_seconds = clock_seconds;
    begin_frame();
}


// `find_or_add_squad_slot` returns the slot of a game squad, and gives a new squad a free slot.
// It returns -1 when all slots are in use.
static int find_or_add_squad_slot(void *squad_object) {
    int slot_index = find_squad_slot(squad_object);
    if (slot_index < 0)
        slot_index = add_squad_slot(squad_object);
    return slot_index;
}


// `is_mission_running` writes whether the mod is on to `is_on`, and returns whether a mission is
// running, judged by a squad update within the last `MISSION_UPDATE_MILLISECONDS`.
bool is_mission_running(bool *is_on) {
    *is_on = is_mod_on;
    DWORD since_update_milliseconds = GetTickCount() - last_squad_update_ticks;
    bool is_recent = since_update_milliseconds < MISSION_UPDATE_MILLISECONDS;
    return last_squad_update_ticks != 0 && is_recent;
}


// `note_squad_update` runs before the game updates a squad. It begins a new frame when needed,
// gives a new squad a slot, and marks the squad as still present.
void note_squad_update(void *squad_object) {
    last_squad_update_ticks = GetTickCount();
    begin_frame_if_new();
    int slot_index = find_or_add_squad_slot(squad_object);
    if (slot_index >= 0)
        squad_slots[slot_index].was_updated = true;
}


// `is_repeated_order` tells whether a new order sends a squad in formation to its current
// destination again, within `REPEATED_ORDER_METERS`.
static bool is_repeated_order(int slot_index, V2 destination) {
    const Squad *squad = &squads[slot_index];
    const SquadSlot *slot = &squad_slots[slot_index];
    // After a refill, the order is never a repeat: otherwise, the new member would stay out of
    // the formation, which only a new set-up lays out again.
    if (!slot->is_forming || slot->is_refilled)
        return false;
    V2 offset = sub(destination, squad->destination);
    return length_squared(offset) < REPEATED_ORDER_METERS * REPEATED_ORDER_METERS;
}


// `note_squad_refilled` marks the slot of a squad that got a new member. `start_formation()`
// clears the mark.
void note_squad_refilled(void *squad_object) {
    int slot_index = find_squad_slot(squad_object);
    if (slot_index >= 0)
        squad_slots[slot_index].is_refilled = true;
}


// `note_route` runs after the game gives a mover of the squad a route. It stores the route for
// `start_formation()` at the next frame, unless the order repeats the current one.
void note_route(void *squad_object, const void *route_list) {
    int slot_index = find_or_add_squad_slot(squad_object);
    if (slot_index < 0)
        return;

    // One entry stays free for the start position that `set_up_squad_route()` adds.
    int count = 0;
    const void *node = read_pointer(route_list, LIST_HEAD);
    while (node && count < MAX_WAYPOINTS - 1) {
        new_routes[slot_index][count] = v2(read_float(node, NODE_X), read_float(node, NODE_Y));
        count++;
        node = read_pointer(node, NODE_NEXT);
    }

    // A repeated order keeps the current formation instead of starting it again.
    SquadSlot *slot = &squad_slots[slot_index];
    if (count > 0 && is_repeated_order(slot_index, new_routes[slot_index][count - 1])) {
        if (!slot->has_logged_repeat)
            write_log("t %.1f order: squad %d (%s) repeats its order, keeps its formation",
                      last_clock_seconds, slot_index, get_order_source(squad_object));
        slot->has_logged_repeat = true;
        return;
    }
    new_route_counts[slot_index] = count;
    slot->has_new_route = true;
    slot->has_logged_repeat = false;
}


// `move_formation_member` replaces the game mover tick for one formation member. The formation
// code sets the velocity, stop state, and steering, and the game turn, friction, and
// integration steps then move the entity.
static void move_formation_member(void *mover, const void *entity, int unit_index) {
    // The base game avoidance counts down here, as in the game mover tick.
    Unit *unit = &units[unit_index];
    int avoid_counter = read_int(mover, MOVER_AVOID_COUNTER) - 1;
    write_int(mover, MOVER_AVOID_COUNTER, avoid_counter < 0 ? 0 : avoid_counter);
    ((MoverFunction)APPLY_PENDING_VELOCITY_ADDRESS)(mover);

    // The game skips steering for an entity whose active byte is 0 (inferred). After the move,
    // the game turns a stopped unit to the mover facing; for a reversing unit, that facing is
    // written here. Otherwise, the unit would turn to the order facing after driving backward.
    if (read_byte(entity, ENTITY_ACTIVE)) {
        read_unit_state(unit, entity);
        float steering = 0;
        if (unit->is_stopped)
            steering = step_aside_for_members(unit_index);
        else
            steering = steer_in_formation(unit_index);
        write_float(mover, MOVER_VELOCITY_X, unit->velocity.x);
        write_float(mover, MOVER_VELOCITY_Y, unit->velocity.y);
        write_byte(mover, MOVER_STOPPED, unit->is_stopped);

        if (unit->is_reversing) {
            write_float(mover, MOVER_FACING_X, unit->facing.x);
            write_float(mover, MOVER_FACING_Y, unit->facing.y);
        }
        TurnFunction turn = (TurnFunction)get_vtable_function(mover, MOVER_TURN_SLOT);
        turn(mover, steering);
    }

    // The unit state is read again; the formation code then sees where the game moved it.
    MoverFunction apply_friction = (MoverFunction)get_vtable_function(mover, MOVER_FRICTION_SLOT);
    MoverFunction integrate = (MoverFunction)get_vtable_function(mover, MOVER_INTEGRATE_SLOT);
    apply_friction(mover);
    integrate(mover);
    read_unit_state(unit, entity);
}


// `cancel_teleport` puts the entity of `unit` back where it stood at the last check, if it moved
// more than `TELEPORT_STEP_METERS` since then, and records the position for the next check.
static void cancel_teleport(Unit *unit, void *entity) {
    V2 position = v2(read_float(entity, ENTITY_X), read_float(entity, ENTITY_Y));
    if (unit->has_guard_position) {
        V2 step = sub(position, unit->guard_position);
        if (length_squared(step) > TELEPORT_STEP_METERS * TELEPORT_STEP_METERS) {
            write_float(entity, ENTITY_X, unit->guard_position.x);
            write_float(entity, ENTITY_Y, unit->guard_position.y);
            position = unit->guard_position;

            // At most one log line per interval; a unit that kept jumping would fill the log.
            if (now_seconds - last_teleport_log_seconds >= TELEPORT_LOG_INTERVAL_SECONDS) {
                last_teleport_log_seconds = now_seconds;
                write_log("t %.1f teleport guard: a unit moved %.1f m in one tick, moved back",
                          last_clock_seconds, len(step));
            }
        }
    }
    unit->guard_position = position;
    unit->has_guard_position = true;
}


// `tick_formation_mover` runs in place of the game mover tick. It moves the mover and returns
// true when its entity is in a formation; otherwise it returns false, and the game tick runs.
bool tick_formation_mover(void *mover) {
    begin_frame_if_new();
    if (!is_mod_on)
        return false;
    void *entity = read_pointer(mover, MOVER_ENTITY);
    int unit_index = find_unit_index(entity);
    if (unit_index < 0)
        return false;
    if (is_teleport_guard_on)
        cancel_teleport(&units[unit_index], entity);
    if (!squad_slots[units[unit_index].squad_index].is_forming)
        return false;
    move_formation_member(mover, entity, unit_index);
    return true;
}


// `hook_hover_tick` runs in place of the hover mover tick, as the loader hook does for the base
// mover tick (0x50e5b0). Order and Phoenix ground vehicles use hover movers, whose own tick the
// loader hook never sees; without this hook, the game would keep moving hover squads.
static void THISCALL hook_hover_tick(void *mover) {
    // `move_formation_member` calls friction and integration through the mover vtable, which
    // runs their hover versions (bobbing, tilt). The lean value that the hover tick copies from
    // mover offset 0xb8 to entity offset 0x20 is skipped: hover integration overwrites it.
    if (!tick_formation_mover(mover))
        original_hover_tick(mover);
}


// `install_hover_tick_hook` hooks the hover mover tick. The hook lives in the core rather than
// the loader: the loader stays unchanged, and cores can then reload during a game.
void install_hover_tick_hook(InstallHookFunction install_hook) {
    original_hover_tick = install_hook(HOVER_MOVER_TICK_ADDRESS, HOVER_MOVER_TICK_STOLEN_BYTES,
                                       (const void *)hook_hover_tick);
    if (!original_hover_tick)
        write_log("hook of the hover mover tick failed: hover units keep the game movement");
}


// `note_move_order` records whether the next formation of a squad drives in reverse. Only
// player orders can be reverse orders.
void note_move_order(void *squad_object, bool is_reverse_order) {
    int slot_index = find_or_add_squad_slot(squad_object);
    if (slot_index < 0)
        return;
    bool is_player_order = !is_computer_squad(squad_object);
    squad_slots[slot_index].is_reverse_pending = is_reverse_order && is_player_order;
}


// `get_game_squad` returns the game squad in a slot, or NULL for a free slot.
void *get_game_squad(int slot_index) {
    return squad_slots[slot_index].squad_object;
}


// `note_squad_destroyed` frees the slot of a game squad before the game destroys it.
// Otherwise, the bridge would keep reading the freed squad object.
void note_squad_destroyed(void *squad_object) {
    int slot_index = find_squad_slot(squad_object);
    if (slot_index >= 0)
        free_squad_slot(slot_index);
}


// `stop_bridge` stops every formation member where it stands before the core DLL is unloaded
// for a reload, as the game squad stop does, and the game sees the members arrive. Otherwise,
// the game would take over mid-move, with waypoints that the formation code did not follow.
void stop_bridge(void) {
    StopMoverFunction stop_mover = (StopMoverFunction)STOP_MOVER_ADDRESS;
    for (int slot_index = 0; slot_index < MAX_SQUADS; slot_index++) {
        const SquadSlot *slot = &squad_slots[slot_index];
        if (!slot->squad_object || !slot->is_forming)
            continue;

        // The game member list is current between frames, while `unit_entities` could still
        // hold a unit destroyed during the last frame.
        int member_count;
        void **members = get_members(slot->squad_object, &member_count);
        for (int member_index = 0; member_index < member_count; member_index++) {
            void *entity = members[member_index];
            if (!is_ground_entity(entity))
                continue;

            // The entity stores its x and y coordinates next to each other, as a game point.
            const void *position = get_field_address(entity, ENTITY_X);
            stop_mover(read_pointer(entity, ENTITY_MOVER), position);
        }
        write_log("squad %d: stopped for the core reload", slot_index);
    }
}


// `note_map_loaded` clears all squads and units after the game loads the grid of a new map, and
// selects the clearance data of that map. It also resets the per-mission states of the dropship
// call and the group focus.
void note_map_loaded(const char *map_name) {
    for (int slot_index = 0; slot_index < MAX_SQUADS; slot_index++)
        free_squad_slot(slot_index);
    unit_count = 0;
    squad_count = 0;
    last_clock_seconds = -1;
    reset_neural_pathing();
    reset_dropship_calls();
    reset_group_focus();
    select_map_clearance(map_name);
    write_log("map %s loaded", map_name);
}
