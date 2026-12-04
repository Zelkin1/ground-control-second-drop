// Force-fire range rings: while the force-fire (attack ground) key is held, a red dotted line
// around each selected artillery squad shows where its first armed member can hit, centered on
// the mean member position. In each direction, the distance from the center to the line is the
// shell reach over the ground there. Squads without artillery get no line. The
// cursor hook in mod/gameplay/dropship/dropship_call.c calls `draw_force_fire_rings` while the
// cursor is over the game view in the normal interface mode.
//
// Addresses are code and data addresses in gc.exe, and the other numbers below are byte offsets
// in game objects.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "mod.h"
#include "game_entity.h"
#include "sim.h"

// Data that the game's normal mode handler tests before it shows the force-fire cursor (shape
// 10): one key state byte per key code, the 16-bit code of the bound force-fire key, and an int
// that must be 0 (TODO: confirm its meaning).
#define KEY_STATES_ADDRESS 0x69bebc
#define FORCE_FIRE_KEY_ADDRESS 0x6a7f8e
#define FORCE_FIRE_BLOCK_ADDRESS 0x69bfe0
// The game interface holds a linked list of client squads. Each node points to a client squad,
// which holds the 16-bit squad id, a selected flag byte, and a pointer to a vector of its 16-bit
// member entity ids. The game's out-of-range cursor test (0x4af9d0) walks the ids the same way,
// from `VECTOR_BEGIN` to `VECTOR_END`.
#define INTERFACE_SQUAD_LIST 0x1a4
#define NODE_OBJECT 0
#define NODE_NEXT 4
#define CLIENT_SQUAD_IS_SELECTED 0x34
#define CLIENT_SQUAD_ENTITY_IDS 0x2c
// Client entity table: an array of `CLIENT_ENTITY_COUNT` entity pointers, indexed by entity id,
// with NULL for empty entries. Each client entity points to its weapon data and holds its shown
// position, which `CL_Entity::Interpolate` (0x4bbe10) updates.
#define CLIENT_ENTITY_TABLE_ADDRESS 0x6e6320
#define CLIENT_ENTITY_COUNT 600
#define CLIENT_ENTITY_TYPE 4
#define CLIENT_ENTITY_WEAPON_DATA 8
#define CLIENT_ENTITY_SHOWN_POSITION 0x44           // x, height, y floats
// Weapon data is the weapon record from WEAPONS.TXT: the float `Range` in meters, and a pointer
// to the mover data, whose kind is `BALLISTIC_MOVER_KIND` for `Ballistic` weapons (artillery).
#define WEAPON_DATA_RANGE 0x20
#define WEAPON_DATA_MOVER 0x98
#define MOVER_DATA_KIND 4
#define BALLISTIC_MOVER_KIND 4
// Entity type fields that `get_launch_height` reads: the height offsets of the child object
// and of the barrel, a barrel flag byte, and a pointer to the fire offsets, whose first entry
// holds x, height, y floats.
#define TYPE_CHILD_OFFSET_HEIGHT 0x44
#define TYPE_BARREL_OFFSET_HEIGHT 0x50
#define TYPE_HAS_BARREL 0x58
#define TYPE_FIRE_OFFSETS 0x5c
#define FIRE_OFFSET_HEIGHT 4
#define GROUND_HEIGHT_ADDRESS 0x4e5e60      // game function: ground height at a map point
// Number of shell reach estimates in `find_arc_reach_meters`. TODO: confirm why 6 are enough.
#define REACH_ITERATIONS 6
#define FORCE_FIRE_RING_TEXTURE "gfx/ingameinterface/colorsandmarkers/sp_dotted_marker_enemy.tga"
// Chosen limits of the reused markers: up to `MAX_RING_RADII` different pairs of radius and kind
// (ring or outline), and up to `MAX_RINGS_PER_RADIUS` markers of one pair in a frame. Further
// markers are not drawn. The markers are never freed, and the limits bound their use of the game
// heap.
#define MAX_RING_RADII 32
#define MAX_RINGS_PER_RADIUS 16

typedef float (*GroundHeightFunction)(float x, float y);

// Markers of one radius and kind, built when first needed and reused in later frames.
typedef struct {
    float radius_meters;
    bool is_outline;                      // outlines for artillery, else rings
    void *rings[MAX_RINGS_PER_RADIUS];    // from `build_ground_ring()` or `build_ground_outline()`
    int built_count;                      // markers built so far
    int used_count;                       // markers drawn in the current frame
} RingSet;

// Fire reach of a selected squad, from `measure_squad_reach`.
typedef struct {
    V2 center;                            // mean member position on the map
    float range_meters;                   // weapon `Range` of the first armed member
    bool is_ballistic;                    // true for artillery
    float launch_height;                  // height at which its shells start
} SquadReach;

static RingSet ring_sets[MAX_RING_RADII];
static int ring_set_count;
// Ring texture, cleared at each start of a show and loaded again.
static void *ring_texture;
// True if the rings were shown at the last call of `draw_force_fire_rings`.
static bool was_showing;


// `is_force_fire_key_down` tells whether the force-fire key is held, with the same test as the
// game's normal mode handler.
static bool is_force_fire_key_down(void) {
    if (*(const int *)FORCE_FIRE_BLOCK_ADDRESS != 0)
        return false;
    uint16_t key_code = *(const uint16_t *)FORCE_FIRE_KEY_ADDRESS;
    const uint8_t *key_states = (const uint8_t *)KEY_STATES_ADDRESS;
    return key_states[key_code] != 0;
}


// `find_client_entity` returns the client entity with the id `entity_id`, or NULL for an empty
// entry or an id outside the table.
static const void *find_client_entity(uint16_t entity_id) {
    if (entity_id >= CLIENT_ENTITY_COUNT)
        return NULL;
    const void *const *entities = (const void *const *)CLIENT_ENTITY_TABLE_ADDRESS;
    return entities[entity_id];
}


// `get_launch_height` returns the height at which the shells of `entity` start: its shown height
// plus the offsets that the aimer arc solver (0x4fb770) adds for the first muzzle.
static float get_launch_height(const void *entity) {
    const float *position = get_field_address(entity, CLIENT_ENTITY_SHOWN_POSITION);
    const void *type = read_pointer(entity, CLIENT_ENTITY_TYPE);
    float height = position[1] + read_float(type, TYPE_CHILD_OFFSET_HEIGHT);
    if (!read_byte(type, TYPE_HAS_BARREL))
        return height;
    height += read_float(type, TYPE_BARREL_OFFSET_HEIGHT);
    const void *fire_offsets = read_pointer(type, TYPE_FIRE_OFFSETS);
    if (fire_offsets)
        height += read_float(fire_offsets, FIRE_OFFSET_HEIGHT);
    return height;
}


// `measure_squad_reach` fills `reach` from the members of `client_squad` that the client entity
// table holds, with the weapon of the first armed member. Returns false for a squad without such
// members, without an armed member, or with a weapon range of 0.
static bool measure_squad_reach(const void *client_squad, SquadReach *reach) {
    // Sum the member positions, and find the first member with a weapon.
    const void *ids = read_pointer(client_squad, CLIENT_SQUAD_ENTITY_IDS);
    const uint16_t *id = read_pointer(ids, VECTOR_BEGIN);
    const uint16_t *end = read_pointer(ids, VECTOR_END);
    V2 sum = v2(0, 0);        // sum of the member positions
    int entity_count = 0;
    const void *armed_entity = NULL;
    for (; id != end; id++) {
        const void *entity = find_client_entity(*id);
        if (!entity)
            continue;
        const float *position = get_field_address(entity, CLIENT_ENTITY_SHOWN_POSITION);
        sum = add(sum, v2(position[0], position[2]));
        entity_count++;
        if (!armed_entity && read_pointer(entity, CLIENT_ENTITY_WEAPON_DATA))
            armed_entity = entity;
    }
    if (entity_count == 0 || !armed_entity)
        return false;

    // The reach comes from that member's weapon. TODO: confirm why only its weapon counts.
    const void *weapon_data = read_pointer(armed_entity, CLIENT_ENTITY_WEAPON_DATA);
    const void *mover_data = read_pointer(weapon_data, WEAPON_DATA_MOVER);
    reach->center = mul(sum, 1.0f / (float)entity_count);
    reach->range_meters = read_float(weapon_data, WEAPON_DATA_RANGE);
    reach->is_ballistic = read_int(mover_data, MOVER_DATA_KIND) == BALLISTIC_MOVER_KIND;
    reach->launch_height = get_launch_height(armed_entity);
    return reach->range_meters > 0;
}


// `find_arc_reach_meters` returns how far a shell of the squad in `reach` reaches from the
// squad center toward `direction`, a unit vector, over the ground there.
static float find_arc_reach_meters(const SquadReach *reach, V2 direction) {
    // As in the arc solvers (0x4fb5a0, 0x4fb680), a shell leaves at the speed of a 45 degree
    // shot over `Range`, `sqrt(g * Range)`. It then reaches a point `h` above the launch height
    // only within `sqrt(Range^2 - 2 * Range * h)` on the ground plane, and the server range test
    // also caps the reach at `Range`. The height `h` depends on the reach itself; the loop
    // takes the ground height at the last estimate, starting at `Range`.
    GroundHeightFunction ground_height = (GroundHeightFunction)GROUND_HEIGHT_ADDRESS;
    float range_meters = reach->range_meters;
    float reach_meters = range_meters;
    for (int iteration = 0; iteration < REACH_ITERATIONS; iteration++) {
        V2 point = add(reach->center, mul(direction, reach_meters));
        float height_gap = ground_height(point.x, point.y) - reach->launch_height;
        float reach_squared = range_meters * range_meters - 2 * range_meters * height_gap;
        reach_meters = reach_squared > 0 ? sqrtf(reach_squared) : 0;
        if (reach_meters > range_meters)
            reach_meters = range_meters;
    }
    return reach_meters;
}


// `shape_arc_outline` spreads the points of `outline` evenly around the squad center in `reach`,
// each at the shell reach in its direction.
static void shape_arc_outline(void *outline, const SquadReach *reach) {
    int point_count = get_ground_outline_point_count(outline);
    for (int point_index = 0; point_index < point_count; point_index++) {
        float angle = 2 * PI * (float)point_index / (float)point_count;
        V2 direction = v2(sinf(angle), cosf(angle));
        float reach_meters = find_arc_reach_meters(reach, direction);
        set_ground_outline_point(outline, point_index, direction.x * reach_meters,
                                 direction.y * reach_meters);
    }
}


// `take_ring` returns a marker of `radius_meters` that is not yet drawn in the current frame,
// and builds one when all are in use: an outline if `is_outline` is true, else a ring. Returns
// NULL when a limit is reached.
static void *take_ring(float radius_meters, bool is_outline) {
    // Find the markers of this radius and kind, or start a set for them.
    RingSet *set = NULL;
    for (int set_index = 0; set_index < ring_set_count; set_index++) {
        RingSet *candidate = &ring_sets[set_index];
        if (candidate->radius_meters == radius_meters && candidate->is_outline == is_outline)
            set = candidate;
    }
    if (!set) {
        if (ring_set_count == MAX_RING_RADII)
            return NULL;
        set = &ring_sets[ring_set_count];
        ring_set_count++;
        set->radius_meters = radius_meters;
        set->is_outline = is_outline;
    }

    // Each ring drawn in a frame needs its own marker: the game queues pointers to the marker
    // lines, and a second draw of one marker would change the lines of the first.
    if (set->used_count == MAX_RINGS_PER_RADIUS)
        return NULL;
    if (set->used_count == set->built_count) {
        void *ring = is_outline ? build_ground_outline(radius_meters)
                                : build_ground_ring(radius_meters);
        set->rings[set->built_count] = ring;
        set->built_count++;
    }
    void *ring = set->rings[set->used_count];
    set->used_count++;
    return ring;
}


void draw_force_fire_rings(const void *game_interface) {
    // All markers are free again for the new frame.
    for (int set_index = 0; set_index < ring_set_count; set_index++)
        ring_sets[set_index].used_count = 0;

    // The texture is loaded again at each start of a show. The game frees all textures at a
    // renderer reset, such as a mission load, and a texture kept from before would be invalid.
    // Without its texture, no ring is drawn.
    bool is_showing = is_force_fire_key_down();
    if (is_showing && !was_showing)
        ring_texture = NULL;
    was_showing = is_showing;
    if (!is_showing)
        return;
    if (!ring_texture)
        ring_texture = load_game_texture(FORCE_FIRE_RING_TEXTURE);
    if (!ring_texture)
        return;

    // The client squads give the selection, the members, and their weapon data.
    const void *node = read_pointer(game_interface, INTERFACE_SQUAD_LIST);
    while (node) {
        const void *client_squad = read_pointer(node, NODE_OBJECT);
        node = read_pointer(node, NODE_NEXT);
        if (!read_byte(client_squad, CLIENT_SQUAD_IS_SELECTED))
            continue;
        SquadReach reach;
        if (!measure_squad_reach(client_squad, &reach))
            continue;
        if (!reach.is_ballistic)
            continue;
        void *ring = take_ring(reach.range_meters, true);
        if (!ring)
            continue;
        shape_arc_outline(ring, &reach);
        draw_ground_ring(ring, reach.center.x, reach.center.y, ring_texture);
    }
}
