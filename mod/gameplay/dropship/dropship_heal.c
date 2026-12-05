// This file adds healing near called dropships (part of the `dropship_reinforce` setting).
// Command APCs have the `healer` key in their entity file, and they no longer heal. Instead,
// each standing called dropship heals the damaged units of allied squads around it once per
// second, and the clients draw a heal ray to each healed unit. A client hook also clears the
// hurt smoke of healed aircraft.
//
// The gc.exe addresses and the stolen byte counts of the hooks are in the gc_*.h headers
// (mod/game/), and the offsets below are byte positions inside game objects.
#include <float.h>
#include <stdbool.h>
#include <stdint.h>

#include "mod.h"
#include "gameplay.h"
#include "pathfinding.h"
#include "dropship.h"

// Game healer, a special object, and its byte size. Once per second, its update heals the first
// damaged allied entity that overlaps the collision object of the healer, never aircraft or the
// healer squad, by 100 hit points. The client draws one heal line per healer object, for 1.5 s
// after each update message. The game function at `SEND_SPECIAL_OBJECT_ADDRESS` sends this
// message.
#define HEALER_SIZE 0x20
// Offsets in a healer: the 16-bit id of the healed entity, the healer entity, and the `float`
// timer until the next heal.
#define HEALER_HEALED_ID 0x0c
#define HEALER_ENTITY 0x14
#define HEALER_TIMER 0x1c
// Heal range in every game healer file.
#define GAME_HEAL_RANGE_METERS 40.0f

// Offsets in a client entity: its 16-bit full and current hit points. When the hit points
// change, the client hit point setter (`SET_POWER_ADDRESS`) starts the model
// animation `UNHURT`, then `HURT` at or below `HURT_HIT_POINT_FRACTION` of the full hit points,
// and `HURT2` at or below 0.3 of them. `MODEL_START_ANIMATION_SLOT` is the index of the
// function that starts an animation by name in the model virtual function table.
#define CLIENT_ENTITY_MAX_HIT_POINTS 0x28
#define CLIENT_ENTITY_HIT_POINTS 0x2a
#define MODEL_START_ANIMATION_SLOT 2
#define HURT_HIT_POINT_FRACTION 0.5f
// Aircraft models have `STAND` and `HURT`, with smoke, but no `UNHURT`.
#define AIRCRAFT_UNHURT_ANIMATION "STAND"

// Entity lists in the server session. The two lists at these offsets hold the entities without
// a mover, including the buildings.
#define SESSION_ENTITY_LISTS 0x350
#define UNARMED_FIXED_ENTITY_LIST 0x1c
#define ARMED_FIXED_ENTITY_LIST 0x2c

// Offsets in a server entity: its team and its 16-bit full hit points. The game
// function at `SEND_HIT_POINTS_ADDRESS` sends new hit points of an entity to the clients.
#define ENTITY_TEAM 8
#define ENTITY_MAX_HIT_POINTS 0x94

// A heal round runs once per second and heals each unit by 100 hit points, as the game healer
// does. `MAX_HEAL_RAYS` bounds the rays of one dropship in a round (chosen). A damage record
// that no round has updated for `DAMAGE_RECORD_RESET_SECONDS` starts over.
#define HEAL_INTERVAL_SECONDS 1.0
#define HEAL_HIT_POINTS 100
#define MAX_HEAL_RAYS 64
#define DAMAGE_RECORD_RESET_SECONDS (2 * HEAL_INTERVAL_SECONDS)

typedef void *(THISCALL *HealerConstructFunction)(void *healer, void *entity, float range_meters,
                                                  float hit_points);
typedef void(THISCALL *SendSpecialObjectFunction)(void *session, void *special_object);
typedef void(THISCALL *SendHitPointsFunction)(void *session, const void *team, int entity_id,
                                              int hit_points);
typedef uint32_t(THISCALL *SetPowerFunction)(void *client_entity, int hit_points);
typedef void(THISCALL *StartAnimationFunction)(void *model, const GameString *name);

// Damage record of one squad slot. Clock values are game clock times.
typedef struct {
    const void *squad;           // squad that owns the record; a new squad in the slot resets it
    int hit_point_sum;           // squad hit points after the last round
    double seen_clock;           // last round that updated the record
    double combat_clock;         // last time the squad lost hit points or a member fired
    double fire_time_sum;        // sum of the member next fire times after the last round
} SquadDamage;

// Heal rays of one dropship in a round: the healer objects owned by its landed dropship, found
// in the container or created, and how many of them this round has used.
typedef struct {
    void *landed_dropship;        // owner of the rays; NULL while it is not found
    void *rays[MAX_HEAL_RAYS];
    int ray_count;
    int used_ray_count;
} HealRays;

static SpecialObjectUpdateFunction original_healer_update;
static SetPowerFunction original_set_power;
// The log notes only the first Command APC heal that the mod skips.
static bool has_logged_command_apc_skip;
// Game clock at the start of the current heal round.
static double heal_round_clock;
// One damage record per server squad slot, at the same index.
static SquadDamage squad_damages[SQUAD_SLOT_COUNT];


// `hook_healer_update` skips the game healer update for Command APCs while `dropship_reinforce`
// is on. They then heal no unit. A healer with a mover in its entity is a Command APC; the
// deployable repair station is a building and keeps healing.
static bool THISCALL hook_healer_update(void *healer) {
    const void *entity = gc_read_pointer(healer, HEALER_ENTITY);
    // For a dead entity, the game update still runs: it releases the entity and returns 0, and
    // the container then deletes the healer. Without it, the healer would outlive its Command APC.
    bool has_mover = gc_read_pointer(entity, ENTITY_MOVER) != NULL;
    bool is_living_command_apc = has_mover && gc_read_byte(entity, ENTITY_ALIVE);
    if (!is_living_command_apc || !dropship_is_call_on())
        return original_healer_update(healer);
    if (!has_logged_command_apc_skip) {
        mod_write_log("dropship: heal: a Command APC heals no unit");
        has_logged_command_apc_skip = true;
    }
    return true;
}


// `start_model_animation` starts the animation `animation_name` of a client model.
static void start_model_animation(void *model, const char *animation_name) {
    void *const *vtable = gc_read_vtable(model);
    StartAnimationFunction start_animation = vtable[MODEL_START_ANIMATION_SLOT];
    GameString name;
    gc_make_game_string(&name, animation_name);
    start_animation(model, &name);
    gc_free_game_string(&name);
}


// `hook_set_power` runs the client hit point setter, then starts the `STAND` animation of an
// aircraft if its hit points rise above half its full hit points. The setter would start `UNHURT`,
// but aircraft models lack it; without this hook, a healed aircraft would keep its smoke.
static uint32_t THISCALL hook_set_power(void *client_entity, int hit_points) {
    int old_hit_points = gc_read_i16(client_entity, CLIENT_ENTITY_HIT_POINTS);
    uint32_t result = original_set_power(client_entity, hit_points);
    void *model = gc_read_pointer(client_entity, CLIENT_ENTITY_MODEL);

    // With `dropship_reinforce` off, the setter runs alone, as in the base game.
    if (!dropship_is_call_on() || !model)
        return result;
    if (!dropship_is_aircraft_type(gc_read_pointer(client_entity, CLIENT_ENTITY_TYPE)))
        return result;

    int max_hit_points = gc_read_i16(client_entity, CLIENT_ENTITY_MAX_HIT_POINTS);
    float hurt_hit_points = (float)max_hit_points * HURT_HIT_POINT_FRACTION;
    int new_hit_points = gc_read_i16(client_entity, CLIENT_ENTITY_HIT_POINTS);
    // An old value of 0 or less means that the game is creating the client entity; it is no heal.
    bool was_hurt = old_hit_points > 0 && (float)old_hit_points <= hurt_hit_points;
    if (was_hurt && (float)new_hit_points > hurt_hit_points)
        start_model_animation(model, AIRCRAFT_UNHURT_ANIMATION);
    return result;
}


// `is_on_spot` tells whether a server entity stands on the spot at `center`.
static bool is_on_spot(const void *entity, V2 center) {
    return dropship_is_same_spot(
        v2(gc_read_float(entity, ENTITY_X), gc_read_float(entity, ENTITY_Y)), center);
}


// `find_landed_dropship` returns the living landed dropship on the spot at `center`, or null if
// there is none. It searches the session lists of entities without a mover; these lists hold
// the buildings. A dropship called under an older core has no heal ray that would lead to it.
static void *find_landed_dropship(const void *session, V2 center) {
    const int list_offsets[] = {UNARMED_FIXED_ENTITY_LIST, ARMED_FIXED_ENTITY_LIST};
    const int list_count = sizeof list_offsets / sizeof list_offsets[0];
    for (int list_index = 0; list_index < list_count; list_index++) {
        int list_offset = SESSION_ENTITY_LISTS + list_offsets[list_index];
        const void *node = gc_read_pointer(session, list_offset);
        while (node) {
            void *entity = gc_read_pointer(node, NODE_OBJECT);
            node = gc_read_pointer(node, NODE_NEXT);
            if (is_on_spot(entity, center) && gc_read_byte(entity, ENTITY_ALIVE))
                return entity;
        }
    }
    return NULL;
}


// `create_heal_ray` creates a game healer object owned by `landed_dropship`, with an inert
// collision object (flags 0x20, no owner), and adds it to the special object container. The
// container sends the object to the clients, and they draw it as a heal ray.
static void *create_heal_ray(void *landed_dropship) {
    void *ray = ((GameNewFunction)GAME_NEW_ADDRESS)(HEALER_SIZE);
    HealerConstructFunction construct_healer = (HealerConstructFunction)HEALER_CONSTRUCT_ADDRESS;
    construct_healer(ray, landed_dropship, GAME_HEAL_RANGE_METERS, 0);
    // With this timer, the game update never heals with the ray, but it still deletes the ray
    // once the dropship is destroyed.
    gc_write_float(ray, HEALER_TIMER, FLT_MAX);
    void *container = (void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    ((AddSpecialObjectFunction)ADD_SPECIAL_OBJECT_ADDRESS)(container, ray);
    return ray;
}


// `find_heal_rays` collects the heal rays of the called dropship at `center` from the special
// object container, up to `MAX_HEAL_RAYS`. The rays live only in the container; a search there
// in each round finds them after a core reload too.
static void find_heal_rays(V2 center, HealRays *rays) {
    rays->landed_dropship = NULL;
    rays->ray_count = 0;
    rays->used_ray_count = 0;
    const void *container = (const void *)SPECIAL_OBJECT_CONTAINER_ADDRESS;
    const void *node = gc_read_pointer(container, CONTAINER_FIRST_NODE);
    while (node && rays->ray_count < MAX_HEAL_RAYS) {
        void *special_object = gc_read_pointer(node, NODE_OBJECT);
        node = gc_read_pointer(node, NODE_NEXT);
        if (gc_read_pointer(special_object, 0) != (const void *)HEALER_VTABLE_ADDRESS)
            continue;
        // A healer with a mover in its entity belongs to a Command APC on the spot. It does not
        // belong to the landed dropship: the landed dropship is a building.
        void *entity = gc_read_pointer(special_object, HEALER_ENTITY);
        if (!is_on_spot(entity, center) || gc_read_pointer(entity, ENTITY_MOVER))
            continue;
        rays->landed_dropship = entity;
        rays->rays[rays->ray_count] = special_object;
        rays->ray_count++;
    }
}


// `show_heal_ray` points the next unused heal ray of the dropship at `member` and sends it to
// the clients. When all rays are in use, it creates one; beyond `MAX_HEAL_RAYS` healed units in
// a round, or when no landed dropship is found, the unit gets no ray.
static void show_heal_ray(void *session, HealRays *rays, V2 center, const void *member) {
    if (rays->used_ray_count == MAX_HEAL_RAYS)
        return;
    if (rays->used_ray_count == rays->ray_count) {
        if (!rays->landed_dropship)
            rays->landed_dropship = find_landed_dropship(session, center);
        if (!rays->landed_dropship)
            return;
        rays->rays[rays->ray_count] = create_heal_ray(rays->landed_dropship);
        rays->ray_count++;
    }
    void *ray = rays->rays[rays->used_ray_count];
    rays->used_ray_count++;

    // The client draws one line per healer object; each healed unit needs its own ray.
    uint16_t *healed_id = gc_get_field_address(ray, HEALER_HEALED_ID);
    *healed_id = gc_read_u16(member, ENTITY_ID);
    ((SendSpecialObjectFunction)SEND_SPECIAL_OBJECT_ADDRESS)(session, ray);
}


// `is_heal_round` tells whether a dropship update at `clock` heals. A round starts once per
// second and covers the updates of all called dropships in that frame.
static bool is_heal_round(double clock) {
    // All called dropships update in the same frame, with the same clock.
    if (clock == heal_round_clock)
        return true;
    // A clock below the round clock comes from a mission restart or a saved game load; without
    // this test, no round would start until the clock caught up.
    bool is_due = clock - heal_round_clock >= HEAL_INTERVAL_SECONDS || clock < heal_round_clock;
    if (is_due)
        heal_round_clock = clock;
    return is_due;
}


// `is_in_combat` tells whether the squad in slot `slot_index` lost hit points or fired within the
// last `COMBAT_PAUSE_SECONDS`, by comparing its hit point sum and next fire time sum with the
// last round. The reinforcement pauses by the same rule.
static bool is_in_combat(int slot_index, const void *squad, double clock) {
    SquadDamage *damage = &squad_damages[slot_index];
    int hit_point_sum = dropship_sum_hit_points(squad);
    double fire_time_sum = dropship_sum_next_fire_times(squad);
    double unseen_seconds = clock - damage->seen_clock;
    bool is_stale = unseen_seconds > DAMAGE_RECORD_RESET_SECONDS || unseen_seconds < 0;
    // A new squad in the slot, an old record, or a clock that went back starts the record over,
    // without a pause; old sums would be compared with unrelated values.
    if (damage->squad != squad || is_stale) {
        damage->squad = squad;
        damage->combat_clock = clock - COMBAT_PAUSE_SECONDS;
    } else if (hit_point_sum < damage->hit_point_sum || fire_time_sum > damage->fire_time_sum) {
        damage->combat_clock = clock;
    }
    damage->hit_point_sum = hit_point_sum;
    damage->fire_time_sum = fire_time_sum;
    damage->seen_clock = clock;
    return clock - damage->combat_clock < COMBAT_PAUSE_SECONDS;
}


// `heal_member` heals `member` by `HEAL_HIT_POINTS`, up to its full hit points, if it is damaged
// and within range of `center`, and sends its new hit points to the clients. Returns true if it
// healed the member.
static bool heal_member(void *session, void *member, V2 center) {
    int16_t *hit_points = gc_get_field_address(member, ENTITY_HIT_POINTS);
    int max_hit_points = gc_read_i16(member, ENTITY_MAX_HIT_POINTS);
    if (*hit_points >= max_hit_points)
        return false;
    V2 offset = sub(v2(gc_read_float(member, ENTITY_X), gc_read_float(member, ENTITY_Y)), center);
    float range_meters = dropship_get_unit_range_meters(member, DROPSHIP_RANGE_METERS);
    if (length_squared(offset) > range_meters * range_meters)
        return false;

    int healed_hit_points = *hit_points + HEAL_HIT_POINTS;
    if (healed_hit_points > max_hit_points)
        healed_hit_points = max_hit_points;
    *hit_points = (int16_t)healed_hit_points;
    SendHitPointsFunction send_hit_points = (SendHitPointsFunction)SEND_HIT_POINTS_ADDRESS;
    send_hit_points(session, gc_get_field_address(member, ENTITY_TEAM),
                    gc_read_u16(member, ENTITY_ID), healed_hit_points);
    return true;
}


// `dropship_heal_near` skips the allied squads in combat and heals the members of the others, with
// one heal ray per healed member. The map point of `center` takes its elements 0 and 2.
void dropship_heal_near(void *session, const float *center, uint8_t team) {
    double clock = gc_get_game_clock();
    if (!is_heal_round(clock))
        return;

    // Each dropship heals on its own; two ships near one unit both heal it.
    V2 center_point = v2(center[0], center[2]);
    HealRays rays;
    find_heal_rays(center_point, &rays);
    IsAlliedTeamFunction is_allied_team = (IsAlliedTeamFunction)IS_ALLIED_TEAM_ADDRESS;
    int healed_count = 0;
    void *const *squads = dropship_get_session_squads(session);
    for (int slot_index = 0; slot_index < SQUAD_SLOT_COUNT; slot_index++) {
        const void *squad = squads[slot_index];
        if (!squad || !is_allied_team(gc_get_squad_team(squad), &team))
            continue;
        if (is_in_combat(slot_index, squad, clock))
            continue;

        int member_count;
        void *const *members = gc_get_members(squad, &member_count);
        for (int member_index = 0; member_index < member_count; member_index++) {
            if (!heal_member(session, members[member_index], center_point))
                continue;
            show_heal_ray(session, &rays, center_point, members[member_index]);
            healed_count++;
        }
        // The record takes the healed hit points; otherwise, the next round would miss damage
        // that takes back only part of this heal.
        squad_damages[slot_index].hit_point_sum = dropship_sum_hit_points(squad);
    }
    if (healed_count > 0)
        mod_write_log("dropship: heal: %d units healed near (%.1f, %.1f), %d heal rays",
                      healed_count, center[0], center[2], rays.used_ray_count);
}


// `dropship_install_heal_hook` hooks the healer update and the client hit points, also while
// `dropship_reinforce` is off. A hook that fails loses only its own change.
void dropship_install_heal_hook(InstallHookFunction install_hook) {
    original_healer_update = install_hook(HEALER_UPDATE_ADDRESS, HEALER_UPDATE_STOLEN_BYTES,
                                          (const void *)hook_healer_update);
    if (!original_healer_update)
        mod_write_log("dropship: hook of the healer update failed: Command APCs still heal");
    original_set_power =
        install_hook(SET_POWER_ADDRESS, SET_POWER_STOLEN_BYTES, (const void *)hook_set_power);
    if (!original_set_power)
        mod_write_log(
            "dropship: hook of the client hit points failed: healed aircraft keep their smoke");
}
