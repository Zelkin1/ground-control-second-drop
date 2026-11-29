// Run-over kills (`--crush`): a moving ground vehicle kills enemy foot units that touch it.
// Contacts are found in a hook on the game's unit physics and recorded; the recorded units
// are killed at the end of the frame, with the kill credited to the vehicle's squad.

#include "mod.h"
#include "game_entity.h"
#include "sim.h"

// Entity fields.
#define ENTITY_RADIUS 0x24
#define ENTITY_ALIVE 0x3c
#define ENTITY_SQUAD_ID 0x3e
#define ENTITY_INVULNERABLE 0xa8
#define ENTITY_KILLER_SQUAD_ID 0xb8                 // read by the game for the kill credit
#define ENTITY_KILLER_CLIENT 0xbc                   // client of the killer squad

// Mover type of a unit type (int field of the type object).
#define TYPE_MOVER_TYPE 0x38
#define MOVER_TYPE_FOOT 1
#define MOVER_TYPE_VEHICLE 3
#define MOVER_TYPE_HOVER 4

// The game damage function hits a unit only when the byte at `DAMAGE_LIMIT_ADDRESS` is 0 or
// the unit's squad has its `SQUAD_DAMAGE_FLAG` byte set. TODO: confirm what both bytes mean.
#define DAMAGE_LIMIT_ADDRESS 0x6eb424
#define SQUAD_DAMAGE_FLAG 0x19
#define SQUAD_CLIENT 0xa4                           // client that owns the squad

// Game function that kills a unit; its argument chooses whether the death effect plays.
#define KILL_UNIT_ADDRESS 0x4fa0f0
#define WITH_DEATH_EFFECT 1

// Game physics step, called by both integrate functions (vehicles have their own) after each
// move. It pushes the unit out of every unit body it overlaps, to 0.3 m apart, and takes away
// its speed toward that unit.
#define PHYSICS_ADDRESS 0x510b20
#define PHYSICS_STOLEN_BYTES 6

// Vehicles slower than `CRUSH_MIN_SPEED_METERS_PER_SECOND` kill nobody. The contact margin
// widens the touch distance: with the radii alone, the game physics pushed the units apart
// before they overlapped in nearly every contact. Its contact test most likely uses larger
// bodies (TODO: confirm the radius at +0xc of the collision object, which the physics reads).
#define CRUSH_MIN_SPEED_METERS_PER_SECOND 1.0f
#define CRUSH_CONTACT_MARGIN_METERS 0.6f            // added to the sum of both radii

typedef void(THISCALL *KillUnitFunction)(void *entity, uint8_t with_effect);
typedef uint8_t(THISCALL *PhysicsFunction)(void *mover, void *old_position);

// Copy of the unit values that the contact test needs, taken at the end of a frame.
// The stored `entity` pointer is only compared, never read, until `kill_run_over_units` finds
// the unit again in its squad.
typedef struct {
    void *entity;
    int slot_index;                                 // squad slot in the game's squad list
    V2 position;
    float radius;
    float speed;
    uint8_t team;
    bool can_take_damage;
    uint16_t squad_id;
    uint32_t squad_client;
} CrushUnit;

// Foot unit to kill at the end of the frame, with the killer values for the kill credit.
typedef struct {
    void *entity;
    int slot_index;
    int killer_slot_index;
    uint16_t killer_squad_id;
    uint32_t killer_client;
} RunOver;

// Units listed at the end of the previous frame, and run-overs found during this frame.
static CrushUnit vehicles[MAX_UNITS];
static CrushUnit foot_units[MAX_UNITS];
static int vehicle_count;
static int foot_count;
static RunOver run_overs[MAX_UNITS];
static int run_over_count;
static PhysicsFunction original_physics;


// `write_u16` writes a 16-bit value at a byte offset in a game object.
static void write_u16(void *object, int offset, uint16_t value) {
    memcpy(&((uint8_t *)object)[offset], &value, sizeof value);
}


// `read_entity_position` returns the ground position of a unit.
static V2 read_entity_position(const void *entity) {
    return v2(read_float(entity, ENTITY_X), read_float(entity, ENTITY_Y));
}


// `read_entity_speed` returns the speed of a unit, from the velocity of its mover.
static float read_entity_speed(const void *entity) {
    const void *mover = read_pointer(entity, ENTITY_MOVER);
    V2 velocity = v2(read_float(mover, MOVER_VELOCITY_X), read_float(mover, MOVER_VELOCITY_Y));
    return len(velocity);
}


// `can_take_damage` tells whether a run-over can kill a unit, with the same tests as the game
// damage function: an invulnerable unit is skipped, and so is a unit that the two damage
// bytes protect.
static bool can_take_damage(const void *entity, const void *squad_object) {
    if (read_byte(entity, ENTITY_INVULNERABLE))
        return false;
    bool is_damage_limited = *(const uint8_t *)DAMAGE_LIMIT_ADDRESS != 0;
    return !is_damage_limited || read_byte(squad_object, SQUAD_DAMAGE_FLAG) != 0;
}


// `make_crush_unit` copies the values of one squad member that the contact test needs.
static CrushUnit make_crush_unit(void *entity, const void *squad_object, int slot_index) {
    return (CrushUnit){
        .entity = entity,
        .slot_index = slot_index,
        .position = read_entity_position(entity),
        .radius = read_float(entity, ENTITY_RADIUS),
        .speed = read_entity_speed(entity),
        .team = read_byte(squad_object, SQUAD_TEAM),
        .can_take_damage = can_take_damage(entity, squad_object),
        .squad_id = read_u16(entity, ENTITY_SQUAD_ID),
        .squad_client = (uint32_t)read_int(squad_object, SQUAD_CLIENT),
    };
}


// `is_on_ground` tells whether a unit can take part in run-overs: it is alive, active, has a
// mover, and is not carried by another unit.
static bool is_on_ground(const void *entity) {
    bool is_alive = read_byte(entity, ENTITY_ALIVE) != 0;
    bool is_active = read_byte(entity, ENTITY_ACTIVE) != 0;
    bool is_carried = read_pointer(entity, ENTITY_CARRIER) != NULL;
    bool has_mover = read_pointer(entity, ENTITY_MOVER) != NULL;
    return is_alive && is_active && has_mover && !is_carried;
}


// `list_crush_units` fills the vehicle and foot unit lists from the members of all squads,
// for the contact tests of the next frame. Ground vehicles and hovercraft both count as
// vehicles; units of other mover types are left out.
static void list_crush_units(void) {
    vehicle_count = 0;
    foot_count = 0;
    for (int slot_index = 0; slot_index < MAX_SQUADS; slot_index++) {
        const void *squad_object = get_game_squad(slot_index);
        if (!squad_object)
            continue;
        int member_count;
        void **members = get_members(squad_object, &member_count);
        for (int member_index = 0; member_index < member_count; member_index++) {
            void *entity = members[member_index];
            if (!is_on_ground(entity))
                continue;
            const void *type_object = read_pointer(entity, ENTITY_TYPE);
            int mover_type = read_int(type_object, TYPE_MOVER_TYPE);
            bool is_vehicle = mover_type == MOVER_TYPE_VEHICLE || mover_type == MOVER_TYPE_HOVER;
            CrushUnit unit = make_crush_unit(entity, squad_object, slot_index);

            // Units beyond `MAX_UNITS` in a list are left out for this frame.
            if (is_vehicle && vehicle_count < MAX_UNITS) {
                vehicles[vehicle_count] = unit;
                vehicle_count++;
            } else if (mover_type == MOVER_TYPE_FOOT && foot_count < MAX_UNITS) {
                foot_units[foot_count] = unit;
                foot_count++;
            }
        }
    }
}


// `find_crush_unit` returns the index of a unit in a crush unit list, or -1 when it is not
// listed.
static int find_crush_unit(const CrushUnit *crush_units, int unit_count, const void *entity) {
    for (int unit_index = 0; unit_index < unit_count; unit_index++) {
        if (crush_units[unit_index].entity == entity)
            return unit_index;
    }
    return -1;
}


// `is_running_over` tells whether a vehicle kills a foot unit: their centers are closer than
// both radii plus `CRUSH_CONTACT_MARGIN_METERS`, the vehicle is fast enough, the foot unit can
// take damage, and the game's alliance test finds their teams not allied.
static bool is_running_over(const CrushUnit *vehicle, const CrushUnit *foot_unit) {
    float touch_distance = vehicle->radius + foot_unit->radius + CRUSH_CONTACT_MARGIN_METERS;
    float distance_squared = length_squared(sub(foot_unit->position, vehicle->position));
    bool is_touching = distance_squared < touch_distance * touch_distance;
    bool is_fast_enough = vehicle->speed >= CRUSH_MIN_SPEED_METERS_PER_SECOND;
    if (!is_touching || !is_fast_enough || !foot_unit->can_take_damage)
        return false;
    IsAlliedTeamFunction is_allied_team = (IsAlliedTeamFunction)IS_ALLIED_TEAM_ADDRESS;
    return is_allied_team(&vehicle->team, &foot_unit->team) == 0;
}


// `record_run_over` adds a foot unit to the units to kill at the end of the frame, once per
// unit: the first vehicle that touches it gets the kill credit.
static void record_run_over(const CrushUnit *foot_unit, const CrushUnit *vehicle) {
    for (int run_over_index = 0; run_over_index < run_over_count; run_over_index++) {
        if (run_overs[run_over_index].entity == foot_unit->entity)
            return;
    }
    if (run_over_count == MAX_UNITS)
        return;
    run_overs[run_over_count] = (RunOver){
        .entity = foot_unit->entity,
        .slot_index = foot_unit->slot_index,
        .killer_slot_index = vehicle->slot_index,
        .killer_squad_id = vehicle->squad_id,
        .killer_client = vehicle->squad_client,
    };
    run_over_count++;
}


// `check_contacts` tests the unit that has just moved against the listed units of the other
// kind. The moved unit uses its current position (and speed, for a vehicle); the other units
// use the values listed at the end of the previous frame.
static void check_contacts(const void *entity) {
    int vehicle_index = find_crush_unit(vehicles, vehicle_count, entity);
    if (vehicle_index >= 0) {
        CrushUnit vehicle = vehicles[vehicle_index];
        vehicle.position = read_entity_position(entity);
        vehicle.speed = read_entity_speed(entity);
        for (int foot_index = 0; foot_index < foot_count; foot_index++) {
            if (is_running_over(&vehicle, &foot_units[foot_index]))
                record_run_over(&foot_units[foot_index], &vehicle);
        }
        return;
    }

    // Moved foot unit; units in neither list are not tested.
    int foot_index = find_crush_unit(foot_units, foot_count, entity);
    if (foot_index < 0)
        return;
    CrushUnit foot_unit = foot_units[foot_index];
    foot_unit.position = read_entity_position(entity);
    for (int index = 0; index < vehicle_count; index++) {
        if (is_running_over(&vehicles[index], &foot_unit))
            record_run_over(&foot_unit, &vehicles[index]);
    }
}


// `hook_physics` tests the unit that has just moved for run-overs, then runs the game physics
// step. Testing first catches the contact while the bodies still overlap and the vehicle still
// has its speed; the physics step would push them apart and take that speed away.
static uint8_t THISCALL hook_physics(void *mover, void *old_position) {
    if (vehicle_count > 0 && foot_count > 0)
        check_contacts(read_pointer(mover, MOVER_ENTITY));
    return original_physics(mover, old_position);
}


// `is_squad_member` tells whether a unit is still in the member list of the squad in a slot.
static bool is_squad_member(const void *entity, int slot_index) {
    const void *squad_object = get_game_squad(slot_index);
    if (!squad_object)
        return false;
    int member_count;
    void **members = get_members(squad_object, &member_count);
    for (int member_index = 0; member_index < member_count; member_index++) {
        if (members[member_index] == entity)
            return true;
    }
    return false;
}


// `kill_run_over_units` kills the recorded foot units through the game's kill function,
// after writing the killer fields that the game uses for the kill credit.
static void kill_run_over_units(void) {
    KillUnitFunction kill_unit = (KillUnitFunction)KILL_UNIT_ADDRESS;
    for (int run_over_index = 0; run_over_index < run_over_count; run_over_index++) {
        const RunOver *run_over = &run_overs[run_over_index];

        // A unit that died in this frame may have left its squad, and its squad may be gone;
        // its fields are read only while it is still in its squad's member list.
        bool is_member = is_squad_member(run_over->entity, run_over->slot_index);
        if (!is_member || !read_byte(run_over->entity, ENTITY_ALIVE))
            continue;
        write_u16(run_over->entity, ENTITY_KILLER_SQUAD_ID, run_over->killer_squad_id);
        write_int(run_over->entity, ENTITY_KILLER_CLIENT, (int)run_over->killer_client);
        kill_unit(run_over->entity, WITH_DEATH_EFFECT);
        write_log("crush: a unit of squad %d run over by squad %d", run_over->slot_index,
                  run_over->killer_slot_index);
    }
    run_over_count = 0;
}


// `note_crush_frame` runs at the end of each frame: it kills the units run over during the
// frame, then lists the units for the next one. Outside an active mission, or with `--crush`
// off, it clears the lists, which turns the contact tests off.
void note_crush_frame(bool is_active) {
    if (!is_active || !is_crush_on) {
        vehicle_count = 0;
        foot_count = 0;
        run_over_count = 0;
        return;
    }

    // No game squad or entity update runs at the frame end. The game deletes a squad when it
    // loses its last member, so a kill in the physics hook could delete a squad in its update.
    kill_run_over_units();
    list_crush_units();
}


// `install_crush_hook` hooks the game physics step when `--crush` is on.
void install_crush_hook(InstallHookFunction install_hook) {
    if (!is_crush_on)
        return;
    original_physics = install_hook(PHYSICS_ADDRESS, PHYSICS_STOLEN_BYTES,
                                    (const void *)hook_physics);
    if (!original_physics)
        write_log("hook of the unit physics failed: no run-over kills");
}
