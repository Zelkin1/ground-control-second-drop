// Vehicles and hovercraft leave tracks in the grass. At each frame, `grass_note_trample_frame`
// stamps the path that each of them covered since its last stamp, and the ground under its body,
// into a grid of cells over the map. The grass draw (grass.c) bends the tufts on the stamped cells
// toward the travel direction stored there, and the grass under a still vehicle stays flat. The
// grass of a cell stands up again over `RECOVERY_SECONDS` after the last pass, and a grid tile
// is freed once all its grass stands. All tracks are cleared at the next map load or
// core load.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "mod.h"
#include "graphics.h"
#include "gc_application.h"
#include "gc_entities.h"
#include "gc_sessions.h"
#include "gc_squads.h"
#include "pathfinding.h"
#include "grass_ground.h"
#include "grass_trample.h"
#include "fog_of_war.h"

// The trample grid covers the terrain grid, 1024 cells of 6.25 m along each side
// (docs/game/path_search.md), with cells of `TRAMPLE_CELL_METERS`. It is split into square
// tiles of `TILE_CELLS` cells along each side, and only the tiles that a unit crossed in the last
// `RECOVERY_SECONDS` hold cells; a dense grid would take 2.5 GB of address space for the 6400 m
// square. The `MAX_TRAMPLE_TILES` tiles of 8 m and 3.8 KB (63 MB in all) cover about a square
// kilometer, a fortieth of the map. Tracks last 2 minutes, and 16 m tiles would run short: a 3 m
// track fills a fifth of each tile it crosses. The 8 m tiles hold about twice as much track per
// megabyte.
#define TRAMPLE_CELL_METERS 0.5f
#define TILE_CELLS 16
#define MAP_METERS (1024 * 6.25f)
#define TILE_GRID_SIDE 800        // tiles along each map side
#define MAP_CELLS (TILE_GRID_SIDE * TILE_CELLS)
#define MAX_TRAMPLE_TILES 16384
#define NO_TILE 0        // `tile_numbers` entry of a tile without cells
// The direction level of a cell is `STANDING_CELL` while no unit crossed it since `find_tile`
// took its tile, or a value from 1 to 255: 1 plus the travel direction of the last unit that
// crossed it, in `DIRECTION_STEPS` steps per turn counterclockwise from map x.
#define STANDING_CELL 0
#define DIRECTION_STEPS 254
#define FULL_TURN 6.28318531f        // 2 pi radians

// The entity radius reaches about half the length of a vehicle. A vehicle is longer than it is
// wide. The track therefore reaches `TRAMPLE_WIDTH_SHARE` of the radius to each side of the
// unit center; the share is a chosen value. A unit stamps its track once it
// moved `MIN_STAMP_STEP_METERS` from where it last stamped; otherwise, a parked unit that
// shifts a little would turn the grass under it at every frame. A move longer than
// `MAX_STAMP_STEP_METERS` since the last stamp is taken as a new unit in a reused entity, and
// stamps nothing.
#define TRAMPLE_WIDTH_SHARE 0.5f
#define FRONT_REACH_SHARE 0.25f        // chosen share of the radius added ahead of the unit
#define MIN_STAMP_STEP_METERS 0.25f
#define MAX_STAMP_STEP_METERS 20.0f

// A still vehicle stamps no track. Without a stamp under its body at each frame, the grass under
// it would stand up again `RECOVERY_SECONDS` after its last move. The body strip lies along the
// heading of the unit. The heading map vector is (sin, cos) of the heading angle at
// `ENTITY_HEADING_ANGLE` (docs/game/entities.md).

// The tracks follow the shown position of each unit, where its model is drawn. At each frame,
// `CL_Entity::Interpolate` (0x4bbe10) moves the shown position of a client entity toward its
// dead-reckoned position by a share of 4 times the frame time, without the velocity. The drawn
// model then trails the server position by about speed / 4: 5 m at 20 m/s. Tracks at the server
// position would flatten the grass ahead of a moving model. The client entity table holds
// pointers indexed by the entity id. Server and client entities share the id.

// After the first pass, the tufts of a cell bend down over `FLATTEN_SECONDS`, a first guess
// (TODO: confirm). After the last pass, they stand up again over `RECOVERY_SECONDS`. Both run
// slowly at the start and at the end (`grass_smooth_step`). A pass over grass that is still rising
// continues the bend from its current lean: the cell keeps the start time of a virtual bend that
// would reach that lean now, found by inverting `grass_smooth_step`. A bend that started from
// upright at the pass would make the grass spring up first.
#define FLATTEN_SECONDS 0.5f
#define RECOVERY_SECONDS 120.0f
// A pass in a new direction over bent grass turns its lean, a map vector of up to unit length,
// from its value at the pass to the new direction over `TURN_SECONDS` (a first guess, TODO:
// confirm), slowly at the start and at the end. A turn at once would make the grass jump. The
// vector moves along a straight line, and on a reversed pass it shrinks through upright on the
// way. The lean at the pass is stored as 2 signed bytes, with `TURN_VECTOR_SCALE` for unit
// length. Below `MIN_LEAN_LENGTH`, the lean has no stable direction, and the grass is drawn as
// untrampled grass.
#define TURN_SECONDS 0.5f
#define TURN_VECTOR_SCALE 127.0f
#define MIN_LEAN_LENGTH 1e-3f

// Cells of one tile, row by row, each row along map x. The times are on the game clock.
typedef struct {
    float bend_start_seconds[TILE_CELLS * TILE_CELLS];        // start of the virtual bend
    float last_pass_seconds[TILE_CELLS * TILE_CELLS];
    float turn_start_seconds[TILE_CELLS * TILE_CELLS];        // pass that started the turn
    int8_t turn_start_x[TILE_CELLS * TILE_CELLS];             // lean at that pass, map x
    int8_t turn_start_y[TILE_CELLS * TILE_CELLS];             // lean at that pass, map y
    uint8_t direction_levels[TILE_CELLS * TILE_CELLS];
    int grid_index;                   // entry of the tile in `tile_numbers`
    float latest_pass_seconds;        // last pass over any cell of the tile
} TrampleTile;

// Map position of a unit stamp, and its direction level: the travel direction, or the heading
// until the unit first moves. The kept stamps hold where each unit last stamped its track.
typedef struct {
    const void *entity;
    float x;
    float y;
    uint8_t direction_level;
} StampedUnit;

// The tiles in use fill the first `tile_count` entries of `tiles`, in no fixed order: the last
// tile moves into the place of a freed tile (`free_risen_tiles`). `tile_numbers` holds, for each
// tile of the map, row by row, its index in `tiles` plus 1, or `NO_TILE`.
static TrampleTile tiles[MAX_TRAMPLE_TILES];
static uint16_t tile_numbers[TILE_GRID_SIDE * TILE_GRID_SIDE];
static int tile_count;
static bool is_full_logged;
// Stamp positions of the units listed in the last frame, in squad and member order, and the
// list that the current frame builds.
static StampedUnit stamped_units[MAX_UNITS];
static StampedUnit next_stamped_units[MAX_UNITS];
static int stamped_count;


// `find_tile` returns the tile at tile column `tile_x` and row `tile_y`. A missing tile is added
// with standing grass when `is_created` is set; otherwise, or when all tiles are in use, the
// result is NULL.
static TrampleTile *find_tile(int tile_x, int tile_y, bool is_created) {
    int grid_index = tile_y * TILE_GRID_SIDE + tile_x;
    int tile_number = tile_numbers[grid_index];
    if (tile_number != NO_TILE)
        return &tiles[tile_number - 1];
    if (!is_created)
        return NULL;

    // A new tile takes the next free entry of `tiles`.
    if (tile_count == MAX_TRAMPLE_TILES) {
        if (!is_full_logged)
            mod_write_log("grass: trample: all %d tiles in use, no new tracks", MAX_TRAMPLE_TILES);
        is_full_logged = true;
        return NULL;
    }
    // Only the direction levels are reset: `find_flat_share` reads no times of a standing cell,
    // and `flatten_cell` writes them before the cell stops standing.
    TrampleTile *tile = &tiles[tile_count];
    memset(tile->direction_levels, STANDING_CELL, sizeof tile->direction_levels);
    tile->grid_index = grid_index;
    tile_count++;
    tile_numbers[grid_index] = (uint16_t)tile_count;
    return tile;
}


// `find_cell` returns the tile that holds the cell at map cell column `cell_x` and row `cell_y`,
// and writes the cell index in that tile to `cell_index`. It returns NULL when `find_tile`
// returns no tile for the cell.
static TrampleTile *find_cell(int cell_x, int cell_y, bool is_created, int *cell_index) {
    TrampleTile *tile = find_tile(cell_x / TILE_CELLS, cell_y / TILE_CELLS, is_created);
    *cell_index = (cell_y % TILE_CELLS) * TILE_CELLS + cell_x % TILE_CELLS;
    return tile;
}


static float invert_smooth_step(float level) {
    return 0.5f - sinf(asinf(1 - 2 * level) / 3);
}


// `find_flat_share` returns how far the grass of a cell is bent at `game_seconds`, from 0 for
// upright grass to 1 for flat grass: the share of the bend done since its start, times the share
// of the rise still to come after the last pass.
static float find_flat_share(const TrampleTile *tile, int cell_index, float game_seconds) {
    if (tile->direction_levels[cell_index] == STANDING_CELL)
        return 0;
    float bend_seconds = game_seconds - tile->bend_start_seconds[cell_index];
    float rise_seconds = game_seconds - tile->last_pass_seconds[cell_index];
    float bend_share = grass_smooth_step(0, FLATTEN_SECONDS, bend_seconds);
    float rise_share = grass_smooth_step(0, RECOVERY_SECONDS, rise_seconds);
    return bend_share * (1 - rise_share);
}


// `find_level_direction` writes the unit map vector of the travel direction that the direction
// level `direction_level` stands for.
static void find_level_direction(uint8_t direction_level, float *direction_x, float *direction_y) {
    float angle = FULL_TURN * (float)(direction_level - 1) / DIRECTION_STEPS;
    *direction_x = cosf(angle);
    *direction_y = sinf(angle);
}


// `find_turned_lean` writes the lean of a cell at `game_seconds`, without its flat share: the
// stored lean at the turn start, moved toward the direction of the last pass by the turn share
// done since then.
static void find_turned_lean(const TrampleTile *tile, int cell_index, float game_seconds,
                             float *lean_x, float *lean_y) {
    float target_x;
    float target_y;
    find_level_direction(tile->direction_levels[cell_index], &target_x, &target_y);
    float turn_seconds = game_seconds - tile->turn_start_seconds[cell_index];
    float turn_share = grass_smooth_step(0, TURN_SECONDS, turn_seconds);
    float start_x = (float)tile->turn_start_x[cell_index] / TURN_VECTOR_SCALE;
    float start_y = (float)tile->turn_start_y[cell_index] / TURN_VECTOR_SCALE;
    *lean_x = start_x + (target_x - start_x) * turn_share;
    *lean_y = start_y + (target_y - start_y) * turn_share;
}


// `start_cell_turn` starts a lean turn of a cell at `game_seconds`, from the lean (`lean_x`,
// `lean_y`), rounded to the stored bytes.
static void start_cell_turn(TrampleTile *tile, int cell_index, float lean_x, float lean_y,
                            float game_seconds) {
    tile->turn_start_seconds[cell_index] = game_seconds;
    tile->turn_start_x[cell_index] = (int8_t)lrintf(lean_x * TURN_VECTOR_SCALE);
    tile->turn_start_y[cell_index] = (int8_t)lrintf(lean_y * TURN_VECTOR_SCALE);
}


// `flatten_cell` records a pass at `game_seconds` with the direction level `direction_level`.
// It moves the bend start back to the start of a virtual bend that reaches the current flat
// share now, and starts a lean turn when the pass changes the direction of bent grass.
static void flatten_cell(TrampleTile *tile, int cell_index, uint8_t direction_level,
                         float game_seconds) {
    float flat_share = find_flat_share(tile, cell_index, game_seconds);
    // Upright grass has no lean to turn from, and bends straight in the new direction. A pass in
    // the same direction lets a running turn go on.
    if (flat_share <= 0) {
        float direction_x;
        float direction_y;
        find_level_direction(direction_level, &direction_x, &direction_y);
        start_cell_turn(tile, cell_index, direction_x, direction_y, game_seconds);
    } else if (direction_level != tile->direction_levels[cell_index]) {
        float lean_x;
        float lean_y;
        find_turned_lean(tile, cell_index, game_seconds, &lean_x, &lean_y);
        start_cell_turn(tile, cell_index, lean_x, lean_y, game_seconds);
    }
    float bend_seconds = FLATTEN_SECONDS * invert_smooth_step(flat_share);
    tile->bend_start_seconds[cell_index] = game_seconds - bend_seconds;
    tile->last_pass_seconds[cell_index] = game_seconds;
    tile->direction_levels[cell_index] = direction_level;
    tile->latest_pass_seconds = game_seconds;
}


// `find_cell_coordinate` returns the cell column or row that holds the map x or y `position`,
// clamped to the map.
static int find_cell_coordinate(float position) {
    int cell = (int)floorf(position / TRAMPLE_CELL_METERS);
    if (cell < 0)
        return 0;
    return cell < MAP_CELLS ? cell : MAP_CELLS - 1;
}


// `make_direction_level` returns the cell value for travel along (`move_x`, `move_y`), rounded
// to the nearest of the `DIRECTION_STEPS` steps.
static uint8_t make_direction_level(float move_x, float move_y) {
    float turns = atan2f(move_y, move_x) / FULL_TURN;
    if (turns < 0)
        turns += 1;
    return (uint8_t)(1 + (int)(turns * DIRECTION_STEPS + 0.5f));
}


// `stamp_track` records a pass at `game_seconds` in the direction `direction_level` in every cell
// with its center within `half_width` of the segment from the start to the end point. These cells
// form a strip with round ends:
//
//      .-----------------------.
//     (  start ---------> end   )      half_width above and below the segment
//      '-----------------------'
//
static void stamp_track(float start_x, float start_y, float end_x, float end_y, float half_width,
                        uint8_t direction_level, float game_seconds) {
    float move_x = end_x - start_x;
    float move_y = end_y - start_y;
    float move_length_squared = move_x * move_x + move_y * move_y;
    float half_width_squared = half_width * half_width;

    // Cells of the bounding box around the strip, each tested by its distance to the segment.
    int min_cell_x = find_cell_coordinate(fminf(start_x, end_x) - half_width);
    int max_cell_x = find_cell_coordinate(fmaxf(start_x, end_x) + half_width);
    int min_cell_y = find_cell_coordinate(fminf(start_y, end_y) - half_width);
    int max_cell_y = find_cell_coordinate(fmaxf(start_y, end_y) + half_width);
    for (int cell_y = min_cell_y; cell_y <= max_cell_y; cell_y++) {
        for (int cell_x = min_cell_x; cell_x <= max_cell_x; cell_x++) {
            float center_x = ((float)cell_x + 0.5f) * TRAMPLE_CELL_METERS;
            float center_y = ((float)cell_y + 0.5f) * TRAMPLE_CELL_METERS;
            // `along` is the dot product of the move with the offset from the start to the
            // center. `share` places the segment point nearest to the center, from the start
            // (0) to the end (1).
            float along = (center_x - start_x) * move_x + (center_y - start_y) * move_y;
            float share = fminf(fmaxf(along / move_length_squared, 0), 1);
            float offset_x = center_x - (start_x + share * move_x);
            float offset_y = center_y - (start_y + share * move_y);
            if (offset_x * offset_x + offset_y * offset_y > half_width_squared)
                continue;
            int cell_index;
            TrampleTile *tile = find_cell(cell_x, cell_y, true, &cell_index);
            if (tile)
                flatten_cell(tile, cell_index, direction_level, game_seconds);
        }
    }
}


// `find_stamped_unit` returns the last frame's record of `entity`, or NULL. The units are listed
// in the same order at each frame, so the record at `likely_index` is tested first; the full
// search runs only after units joined or left the list.
static const StampedUnit *find_stamped_unit(const void *entity, int likely_index) {
    if (likely_index < stamped_count && stamped_units[likely_index].entity == entity)
        return &stamped_units[likely_index];
    for (int unit_index = 0; unit_index < stamped_count; unit_index++) {
        if (stamped_units[unit_index].entity == entity)
            return &stamped_units[unit_index];
    }
    return NULL;
}


// `stamp_body` stamps the ground under the unit of `body` with its direction level: a strip of
// `half_width` around the position in `body`, along the unit heading vector
// (`heading_x`, `heading_y`). The strip covers about the body length, and reaches a little
// farther ahead of the unit.
static void stamp_body(const StampedUnit *body, float heading_x, float heading_y, float half_width,
                       float game_seconds) {
    // The segment ends lie `half_width` short of their distances from the center: the entity
    // radius behind it, and the radius grown by `FRONT_REACH_SHARE` in front of it. The round
    // strip ends then reach these distances.
    float radius = gc_read_float(body->entity, ENTITY_RADIUS);
    float back_distance = radius - half_width;
    float front_distance = radius * (1 + FRONT_REACH_SHARE) - half_width;
    float x = body->x;
    float y = body->y;
    stamp_track(x - heading_x * back_distance, y - heading_y * back_distance,
                x + heading_x * front_distance, y + heading_y * front_distance, half_width,
                body->direction_level, game_seconds);
}


// `find_shown_position` writes into `x` and `y` the map position where the model of `entity` is
// drawn: the shown position of its client entity, or the server position of `entity` when it has
// no client entity.
static void find_shown_position(const void *entity, float *x, float *y) {
    *x = gc_read_float(entity, ENTITY_X);
    *y = gc_read_float(entity, ENTITY_Y);
    uint16_t entity_id = gc_read_u16(entity, ENTITY_ID);
    if (entity_id >= CLIENT_ENTITY_COUNT)
        return;
    const void *const *client_entities = (const void *const *)CLIENT_ENTITY_TABLE_ADDRESS;
    const void *client_entity = client_entities[entity_id];
    if (!client_entity)
        return;
    *x = gc_read_float(client_entity, CLIENT_ENTITY_SHOWN_POSITION);
    *y = gc_read_float(client_entity, CLIENT_ENTITY_SHOWN_Y);
}


// `stamp_track_move` stamps the track of the unit of `current` from its last stamp position to its
// position in `current`, and returns the stamp to keep for the next frame. A unit seen for the
// first time only gets `current` recorded, with the direction level of its heading.
static StampedUnit stamp_track_move(const StampedUnit *current, int likely_index, float half_width,
                                    float game_seconds) {
    StampedUnit unit = *current;
    const StampedUnit *last = find_stamped_unit(current->entity, likely_index);
    if (!last)
        return unit;
    float move_x = unit.x - last->x;
    float move_y = unit.y - last->y;
    float move_length = sqrtf(move_x * move_x + move_y * move_y);
    // Shorter moves keep the last stamp position, and add up until they reach the minimum step.
    if (move_length < MIN_STAMP_STEP_METERS) {
        unit.x = last->x;
        unit.y = last->y;
        unit.direction_level = last->direction_level;
        return unit;
    }
    if (move_length <= MAX_STAMP_STEP_METERS) {
        unit.direction_level = make_direction_level(move_x, move_y);
        stamp_track(last->x, last->y, unit.x, unit.y, half_width, unit.direction_level,
                    game_seconds);
    }
    return unit;
}


// `stamp_unit` stamps the track of `entity` since its last stamp and the ground under its
// body, both at its shown position, and returns the stamp to keep for the next frame. The track
// width is `TRAMPLE_WIDTH_SHARE` of the entity radius to each side.
static StampedUnit stamp_unit(const void *entity, int likely_index, float game_seconds) {
    float half_width = TRAMPLE_WIDTH_SHARE * gc_read_float(entity, ENTITY_RADIUS);
    float angle = gc_read_float(entity, ENTITY_HEADING_ANGLE);
    float heading_x = sinf(angle);
    float heading_y = cosf(angle);
    StampedUnit current = {
        .entity = entity,
        .direction_level = make_direction_level(heading_x, heading_y),
    };
    find_shown_position(entity, &current.x, &current.y);
    StampedUnit unit = stamp_track_move(&current, likely_index, half_width, game_seconds);

    // The body strip lies under the model at its position of this frame, and takes the
    // direction level of the track. After a short move, `unit` keeps the last stamp position.
    StampedUnit body = current;
    body.direction_level = unit.direction_level;
    stamp_body(&body, heading_x, heading_y, half_width, game_seconds);
    return unit;
}


// `free_risen_tiles` frees the tiles that no unit crossed in the last `RECOVERY_SECONDS`, where
// all grass stands again. The last tile moves into each freed place, and is tested next.
static void free_risen_tiles(float game_seconds) {
    int tile_index = 0;
    while (tile_index < tile_count) {
        TrampleTile *tile = &tiles[tile_index];
        if (game_seconds - tile->latest_pass_seconds < RECOVERY_SECONDS) {
            tile_index++;
            continue;
        }
        tile_numbers[tile->grid_index] = NO_TILE;
        tile_count--;
        if (tile_index < tile_count) {
            *tile = tiles[tile_count];
            tile_numbers[tile->grid_index] = (uint16_t)(tile_index + 1);
        }
    }
}


// `grass_note_trample_frame` stamps the tracks and bodies of all vehicles and hovercraft on the
// ground (`gc_is_on_ground`) that the fog of war does not hide, keeps their stamps for the next
// frame, and frees the tiles where all grass stands again.
void grass_note_trample_frame(bool is_mission) {
    if (!is_mission) {
        stamped_count = 0;
        return;
    }
    float game_seconds = (float)gc_get_game_clock();

    // Squad slots and members in order. This order keeps most units at the same list index as
    // in the last frame (`find_stamped_unit`).
    int next_count = 0;
    for (int slot_index = 0; slot_index < MAX_SQUADS; slot_index++) {
        const void *squad_object = bridge_get_game_squad(slot_index);
        if (!squad_object)
            continue;
        uint8_t team = gc_read_byte(squad_object, SQUAD_TEAM);
        int member_count;
        void **members = gc_get_members(squad_object, &member_count);
        for (int member_index = 0; member_index < member_count; member_index++) {
            const void *entity = members[member_index];
            // Units beyond the first `MAX_UNITS` leave no tracks.
            if (next_count == MAX_UNITS || !gc_is_on_ground(entity))
                continue;
            if (!gc_is_vehicle_mover_type(gc_read_mover_type(entity)))
                continue;
            // A track would show where the fog of war hides the unit. The hidden unit also gets
            // no stamp; otherwise, its first frame in sight would stamp a track along its hidden
            // path.
            float x = gc_read_float(entity, ENTITY_X);
            float y = gc_read_float(entity, ENTITY_Y);
            if (fog_is_unit_hidden(team, gc_read_pointer(entity, ENTITY_TYPE), x, y))
                continue;
            next_stamped_units[next_count] = stamp_unit(entity, next_count, game_seconds);
            next_count++;
        }
    }
    memcpy(stamped_units, next_stamped_units, next_count * sizeof stamped_units[0]);
    stamped_count = next_count;
    free_risen_tiles(game_seconds);
}


// `grass_clear_trample_grid` removes all tracks and frees all tiles. The tile contents are reset
// only when `find_tile` takes them again.
void grass_clear_trample_grid(void) {
    memset(tile_numbers, NO_TILE, sizeof tile_numbers);
    tile_count = 0;
    is_full_logged = false;
    stamped_count = 0;
}


bool grass_find_trampled(float x, float y, float game_seconds, TrampledGrass *trampled) {
    bool is_inside = x >= 0 && y >= 0 && x < MAP_METERS && y < MAP_METERS;
    if (!is_inside)
        return false;
    int cell_x = (int)(x / TRAMPLE_CELL_METERS);
    int cell_y = (int)(y / TRAMPLE_CELL_METERS);
    int cell_index;
    const TrampleTile *tile = find_cell(cell_x, cell_y, false, &cell_index);
    if (!tile)
        return false;
    float flat_share = find_flat_share(tile, cell_index, game_seconds);
    if (flat_share <= 0)
        return false;
    // The lean length scales the flat share. This scaling brings the grass through upright
    // during a reversed turn.
    float lean_x;
    float lean_y;
    find_turned_lean(tile, cell_index, game_seconds, &lean_x, &lean_y);
    float lean_length = sqrtf(lean_x * lean_x + lean_y * lean_y);
    if (lean_length < MIN_LEAN_LENGTH)
        return false;
    *trampled = (TrampledGrass){
        .direction_x = lean_x / lean_length,
        .direction_y = lean_y / lean_length,
        .flat_share = flat_share * lean_length,
    };
    return true;
}
