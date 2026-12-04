#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "game_entity.h"
#include "sim.h"
#include "fog_of_war.h"
#include "../../gameplay/dropship/dropship.h"

// Fog of war: ground that no unit of the local player's team or of an allied team has come near
// is drawn black at its true height. Each frame, every unit of these teams marks the map cells
// within the view range of its unit type as explored and as seen, with a soft outer edge; animals
// reveal nothing. Explored ground that no unit sees in the current frame is drawn dark, and the
// enemy units and animals on it are hidden, with their grass tracks (grass_trample.c). Static
// props are drawn black on unexplored ground and dark on unseen ground. The other models on
// unexplored ground are hidden, and the animated props and buildings among them are drawn dark on
// unseen ground. The grass (grass.c) dims the ground through
// `find_fog_light_factor`, and the minimap (fog_minimap.c) through `find_cloudless_fog_light`.
// With the `fog_of_war_gray` setting off, explored ground counts as seen and is not drawn dark.
// With the `fog_of_war_gray_only` setting on, unexplored ground is drawn as explored ground that
// no unit sees, and nothing is drawn black.
// With the `fog_of_war_fade` setting on, the light of the dimmed models fades over 0.5 s instead
// of switching at once. With the `fog_of_war` setting off, the draws are unchanged.

// The terrain draw (0x43b7a0, thiscall with the terrain, the view, and the static model tree,
// `ret 8`) and the functions that it calls (the quadtree walk 0x43bae0 and the vertex functions
// 0x43b090 and 0x43b290) read every height and lightmap byte through the heightmap pointer at
// terrain `+0x10`. Elsewhere in the game, only the map load and the ground height code use the
// heightmap, and the grass reads it through `read_true_heightmap`. A copy put in place of the
// pointer during the draw then changes only the drawn ground. The hook
// replaces the first 10 bytes of the draw, which hold the instructions `push ebp`,
// `mov ebp, esp`, `push -1`, and `push imm32`.
#define TERRAIN_DRAW_ADDRESS 0x43b7a0
#define TERRAIN_DRAW_STOLEN_BYTES 10
#define SETTINGS_POINTER_ADDRESS 0x6a8094
#define SETTINGS_TERRAIN 0x850
#define TERRAIN_HEIGHTMAP 0x10
// A map cell is 4 bytes: the height, then the red, green, and blue lightmap bytes. Each cell is
// one terrain vertex, 12.5 m from the next.
#define MAP_SIDE_CELLS 512
#define MAP_CELL_BYTES 4
#define CELL_HEIGHT 0
#define MAP_CELL_METERS 12.5f
#define MAP_CELL_COUNT (MAP_SIDE_CELLS * MAP_SIDE_CELLS)
#define UNEXPLORED_LIGHT 0                    // lightmap level of unexplored cells: black
// The explored, seen, and light levels of a cell run from 0 to `MAX_LEVEL`. Within the outer
// `REVEAL_EDGE_METERS` of a unit's view range, the levels that the unit gives fall from full to 0
// at the view range; a sharp edge would show the sawtooth of the terrain triangles. Ground counts
// as explored or seen from `HALF_LEVEL` on. Explored ground that no unit sees keeps 0.4 of its
// light; half light would look too bright.
#define MAX_LEVEL 255
#define HALF_LEVEL 128
#define UNSEEN_LIGHT_LEVEL 102                // light level of explored ground that no unit sees
#define REVEAL_EDGE_METERS 50.0f

// The terrain draw multiplies the lightmap of its vertices by a scrolling cloud level
// (docs/game/drawing.md, "Terrain"). Unseen ground is shown without cloud shadows: its shown
// lightmap divides that level out, and the mean level of the cloud map takes its place. The
// cloud map is a 128 by 128 byte grid that repeats over the map: the cloud level of map cell
// (`x`, `y`) depends only on `x` and `y` modulo `CLOUD_MAP_SIDE`. The settings block holds the
// cloud switch, and the terrain the cloud map pointer and the scroll offset, in 1/256 of a cell.
#define SETTINGS_IS_CLOUD_ON 0x7e4                  // byte, nonzero with cloud shadows on
#define TERRAIN_CLOUD_MAP 0xc
#define TERRAIN_CLOUD_OFFSET 0x28
#define CLOUD_MAP_SIDE 128
#define CLOUD_MAP_MASK 0x7f                         // `CLOUD_MAP_SIDE - 1`, for modulo
#define CLOUD_ENTRY_COUNT (CLOUD_MAP_SIDE * CLOUD_MAP_SIDE)
#define CLOUD_STEP_SHIFT 8                          // offset bits below a whole cell
#define CLOUD_FRACTION_MASK 0xff

// The scene draw (0x42ad50) first draws the static models through the lit model draw (0x42a2e0,
// hooked by grass.c). The terrain draw collects these models from the model quadtree into the
// list at settings `+0x8f8`, with the count at `+0x8f0`. The scene draw then draws the animated
// props and the entity models of the list at `+0x894` (count at `+0x88c`) through the scene
// model draw (0x42a750). Both draws are cdecl with the view as argument. The hook replaces the
// first 7 bytes of the scene model draw, the instructions `push -1; push imm32`.
#define SCENE_MODEL_DRAW_ADDRESS 0x42a750
#define MODEL_DRAW_STOLEN_BYTES 7
#define SETTINGS_STATIC_MODEL_COUNT 0x8f0
#define SETTINGS_STATIC_MODELS 0x8f8
#define SETTINGS_SCENE_MODEL_COUNT 0x88c
#define SETTINGS_SCENE_MODELS 0x894
// A model holds its transform at `+0x3c`, with the position (x, height, map y) at transform
// `+0x34`. The offsets below add up the two.
#define MODEL_X 0x70
#define MODEL_MAP_Y 0x78
#define MAX_SHOWN_MODELS 8192                 // longer model lists are drawn in full

// The reveal radius of a unit is the view range of its unit type (`ViewRange`,
// docs/game/aiming.md). The local player is the player of the in-game interface, which the
// client session holds.
#define TYPE_VIEW_RANGE 0xb4
// `EntityData::LoadMe` (0x4212c0, at 0x422537) stores `EasterEggAnimalType` in the unit type
// byte at `TYPE_ANIMAL_KIND`: 1 to 4 for the animals (cows, bird flocks, walking pines and the
// like), 0 for the other types. The animals are on team 4, which the alliance test counts as
// allied to every team; the fog of war treats them as enemies instead.
#define TYPE_ANIMAL_KIND 0x120
#define SESSION_CLIENT_POINTER_ADDRESS 0x6e611c
#define CLIENT_SESSION 0xac
#define SESSION_INTERFACE 0x38
// The ground within `LANDING_REVEAL_METERS` of the landing point of each game dropship of the
// team counts as seen until the dropship's squads are on the ground. Landing points beyond the
// first `MAX_LANDING_DROPSHIPS` reveal nothing.
#define LANDING_REVEAL_METERS 300.0f
#define MAX_LANDING_DROPSHIPS 16
// The drop zones of the team count as seen within the same radius until a unit of the team sees.
// Drop zones beyond the first `MAX_DROP_ZONES` reveal nothing.
#define MAX_DROP_ZONES 32
// The ship and shadow models of up to 32 dropships that land, stand, or take off show at full
// light. The models of further dropships follow the fog. TODO: confirm that a mission never has
// more than 32 such dropships at once.
#define MAX_DROPSHIP_MODELS 64

// On explored ground that no unit of the team sees, the enemy units are hidden, but the animated
// props and the buildings stay shown. Only the client entities (docs/game/sessions.md, section
// "Client entities") tie a drawn model to a unit. The client entity table holds
// `CLIENT_ENTITY_COUNT` entity pointers, indexed by entity id, NULL for unused ids.
#define CLIENT_ENTITY_TABLE_ADDRESS 0x6e6320
#define CLIENT_ENTITY_COUNT 600

#define CLIENT_ENTITY_TYPE 4
#define CLIENT_ENTITY_MODEL 0xc
#define CLIENT_ENTITY_TEAM 0x21                     // team byte
#define CLIENT_ENTITY_SHOWN_POSITION 0x44           // x, height, map y floats
#define SHOWN_POSITION_Y 2                          // index of the map y float

// Static props are drawn black on unexplored ground and dark on unseen ground. The clipper stores
// pointers to the Direct3D vertices of each polygon at settings `+0`, with their count at
// `+0x190`. Renderer slot 37 (0x434910) copies these vertices and draws them as one triangle fan
// through the device at renderer `+0x40` (docs/game/drawing.md, "Polygon pipeline"). Its hook
// draws a copy instead, with darker diffuse colors and the same alpha. A darker color table
// (`[0x6ade00]`) would leave the static props lit, as their colors reach slot 37 already lit. The
// models are drawn in `LIGHT_STEP_COUNT` groups, one per light step, from black (step 0) to full
// light (`FULL_LIGHT_STEP`). The hook replaces the first 7 bytes of slot 37, the instructions
// `push ebx; mov ebx, [0x6a8094]`.
#define POLYGON_DRAW_ADDRESS 0x434910
#define POLYGON_DRAW_STOLEN_BYTES 7
#define SETTINGS_POLYGON_VERTICES 0
#define SETTINGS_POLYGON_VERTEX_COUNT 0x190
// The vertex pointer array ends at the count: 0x190 bytes hold 100 pointers.
#define MAX_POLYGON_VERTICES 100
#define RENDERER_DEVICE 0x40
// Screen x, y, z, rhw, diffuse, specular, and two texture coordinate pairs (`PolygonVertex`).
#define POLYGON_VERTEX_FORMAT 0x2c4
// A diffuse color is 4 bytes, from the lowest: blue, green, red, alpha.
#define ALPHA_MASK 0xff000000u
#define ALPHA_SHIFT 24
#define COLOR_CHANNEL_BITS 8
#define COLOR_CHANNEL_MASK 0xffu
// Black and 60 steps above it: the unseen light (0.4) falls on a whole step (24), and the model
// fades of the `fog_of_war_fade` setting move in steps too small to see.
#define LIGHT_STEP_COUNT 61
#define FULL_LIGHT_STEP (LIGHT_STEP_COUNT - 1)
#define MODEL_FADE_SECONDS 0.5f                     // duration of a model light fade
#define NO_LIGHT_STEP 0xff                          // step of a hidden model

typedef void(THISCALL *DrawTerrainFunction)(void *terrain, void *view, void *model_tree);
typedef void(THISCALL *DrawPolygonFunction)(void *renderer);

// A Direct3D vertex of the format `POLYGON_VERTEX_FORMAT`.
typedef struct {
    float screen_position[4];
    uint32_t diffuse;
    uint32_t specular;
    float texture_coordinates[4];
} PolygonVertex;

static const ModConfig *fog_config;
static DrawTerrainFunction original_draw_terrain;
static DrawModelListFunction original_draw_scene_models;
static DrawPolygonFunction original_draw_polygon;
// The models on explored ground, which replace a model list during its draw.
static void *shown_models[MAX_SHOWN_MODELS];
// The heightmap that the terrain draw reads, and three levels per map cell. All hold the cells
// row by row: the cell at (`cell_x`, `cell_y`) has the index `cell_y * MAP_SIDE_CELLS + cell_x`.
// The explored level is the highest that any unit gave the cell since the map load, and the seen
// level the highest in the current frame. The light level scales the cell's lightmap bytes in
// `shown_heightmap`.
static uint8_t shown_heightmap[MAP_CELL_COUNT * MAP_CELL_BYTES];
static uint8_t explored_levels[MAP_CELL_COUNT];
static uint8_t seen_levels[MAP_CELL_COUNT];
static uint8_t light_levels[MAP_CELL_COUNT];
// The light level of unseen ground per cloud map entry, row by row, with the cloud shadows of
// the current frame divided out.
static uint8_t unseen_light_levels[CLOUD_ENTRY_COUNT];
// The models of the enemy units and animals on ground that no unit of the team sees, of all
// buildings, and of all other units, found once per frame.
static void *unseen_unit_models[CLIENT_ENTITY_COUNT];
static int unseen_unit_model_count;
static void *building_models[CLIENT_ENTITY_COUNT];
static int building_model_count;
static void *unit_models[CLIENT_ENTITY_COUNT];
static int unit_model_count;
// The dropship models noted by `note_moving_dropship_models` since the last `note_fog_frame`,
// and the models that the draws of the current frame show at full light. The dropship visual
// updates could run before or after `note_fog_frame`. With one list cleared there, the list
// could be empty during the draws.
static void *noted_dropship_models[MAX_DROPSHIP_MODELS];
static int noted_dropship_model_count;
static void *dropship_models[MAX_DROPSHIP_MODELS];
static int dropship_model_count;
// The light step of each model in the model list being drawn, by list index, and the light step
// of the model group being drawn, which the slot 37 hook applies to the copy of each polygon.
static uint8_t model_light_steps[MAX_SHOWN_MODELS];
static uint8_t polygon_light_step = FULL_LIGHT_STEP;
static PolygonVertex dimmed_vertices[MAX_POLYGON_VERTICES];
// The model light fade of each map cell, in the cell order of `explored_levels`: the light level
// at the fade start, the target light level, and the start time on the game clock. The fades are
// kept per cell rather than per model, as the draws see only the models in view. A model revealed
// out of view would otherwise start its fade when the camera turns to it.
static uint8_t model_fade_start_lights[MAP_CELL_COUNT];
static uint8_t model_target_lights[MAP_CELL_COUNT];
static float model_fade_start_seconds[MAP_CELL_COUNT];
// Set at each map load and while `fog_of_war_fade` is off: the next update puts every cell at
// its target light, without a fade.
static bool is_model_fade_reset_pending = true;
// The true heightmap that `shown_heightmap` copies the explored cells from.
static const uint8_t *source_heightmap;
// Set at each map load: the next frame clears the explored cells.
static bool is_reset_pending = true;
// The true heightmap while the terrain holds `shown_heightmap` during its draw, NULL otherwise.
static const uint8_t *swapped_heightmap;
// Set in each mission frame once the explored cells are up to date. Without it, the models of
// the menu scenes would be tested against the explored cells of the last mission map.
static bool is_fog_ready;
// The local player's team byte in the last mission frame.
static uint8_t fog_team;
// The bit mask of the teams that revealed ground in the last log line, one bit per team byte.
static unsigned logged_team_mask;


// `find_terrain` returns the terrain object, or NULL before the settings block exists.
static const void *find_terrain(void) {
    const void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    return settings ? read_pointer(settings, SETTINGS_TERRAIN) : NULL;
}


// `is_fog_active` tells whether the draws hide ground: the `fog_of_war` setting is on, and the
// explored cells are up to date for the current mission frame.
static bool is_fog_active(void) {
    return fog_config && fog_config->is_fog_of_war_on && is_fog_ready;
}


// `is_unexplored_drawn_gray` returns true while the `fog_of_war_gray_only` setting is on. The
// draws then treat every cell as explored, and no ground is black. `is_ground_explored` still
// reads the true explored levels, which the dropship call checks.
static bool is_unexplored_drawn_gray(void) {
    return fog_config->is_fog_of_war_gray_only_on;
}


// `prepare_shown_heightmap` starts the explored cells of a new map: it marks every cell as
// unexplored and fills `shown_heightmap` with the unexplored ground. It does nothing while the
// map and its explored cells stay the same.
static void prepare_shown_heightmap(const uint8_t *heightmap) {
    if (heightmap == source_heightmap && !is_reset_pending)
        return;

    // Unexplored ground keeps its true height, which shows its shape, and is drawn black.
    for (int cell_index = 0; cell_index < MAP_CELL_COUNT; cell_index++) {
        int byte_index = cell_index * MAP_CELL_BYTES;
        uint8_t *cell = &shown_heightmap[byte_index];
        memset(cell, UNEXPLORED_LIGHT, MAP_CELL_BYTES);
        cell[CELL_HEIGHT] = heightmap[byte_index + CELL_HEIGHT];
    }
    memset(explored_levels, 0, sizeof explored_levels);
    memset(seen_levels, 0, sizeof seen_levels);
    memset(light_levels, UNEXPLORED_LIGHT, sizeof light_levels);
    source_heightmap = heightmap;
    is_reset_pending = false;
    is_model_fade_reset_pending = true;
    write_log("fog of war: new map");
}


// `clamp_cell` limits a cell coordinate along either map axis to the map.
static int clamp_cell(int cell) {
    if (cell < 0)
        return 0;
    return cell < MAP_SIDE_CELLS ? cell : MAP_SIDE_CELLS - 1;
}


// `find_reveal_level` returns the level that a unit with the view range `radius` gives a cell at
// `distance` from it: `MAX_LEVEL` up to the outer `REVEAL_EDGE_METERS` of the range, then falling
// along a smoothstep curve to 0 at the range.
static uint8_t find_reveal_level(float distance, float radius) {
    float edge_share = clamp_float((radius - distance) / REVEAL_EDGE_METERS, 0, 1);
    float smooth_share = edge_share * edge_share * (3 - 2 * edge_share);
    return (uint8_t)(smooth_share * MAX_LEVEL + 0.5f);
}


// `reveal_circle` raises the seen and explored levels of the map cells within `radius` of the map
// position (`x`, `y`) to the levels that `find_reveal_level` gives them. Cells closer than the
// edge get `MAX_LEVEL` without the square root.
static void reveal_circle(float x, float y, float radius) {
    int first_x = clamp_cell((int)floorf((x - radius) / MAP_CELL_METERS));
    int last_x = clamp_cell((int)ceilf((x + radius) / MAP_CELL_METERS));
    int first_y = clamp_cell((int)floorf((y - radius) / MAP_CELL_METERS));
    int last_y = clamp_cell((int)ceilf((y + radius) / MAP_CELL_METERS));
    float radius_squared = radius * radius;
    float inner_radius = fmaxf(radius - REVEAL_EDGE_METERS, 0);
    float inner_radius_squared = inner_radius * inner_radius;

    for (int cell_y = first_y; cell_y <= last_y; cell_y++) {
        float offset_y = cell_y * MAP_CELL_METERS - y;
        for (int cell_x = first_x; cell_x <= last_x; cell_x++) {
            float offset_x = cell_x * MAP_CELL_METERS - x;
            float distance_squared = offset_x * offset_x + offset_y * offset_y;
            if (distance_squared > radius_squared)
                continue;
            uint8_t level = MAX_LEVEL;
            if (distance_squared > inner_radius_squared)
                level = find_reveal_level(sqrtf(distance_squared), radius);
            int cell_index = cell_y * MAP_SIDE_CELLS + cell_x;
            if (level > seen_levels[cell_index])
                seen_levels[cell_index] = level;
            if (level > explored_levels[cell_index])
                explored_levels[cell_index] = level;
        }
    }
}


// `update_unseen_light_levels` fills `unseen_light_levels` for the cloud shadows of the current
// frame: `UNSEEN_LIGHT_LEVEL` times the mean cloud level, divided by the cloud level that the
// terrain draw applies to each entry. Without cloud shadows, each entry is `UNSEEN_LIGHT_LEVEL`.
static void update_unseen_light_levels(const void *terrain) {
    const void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    const uint8_t *cloud_map = read_pointer(terrain, TERRAIN_CLOUD_MAP);
    bool is_cloud_on = cloud_map && read_byte(settings, SETTINGS_IS_CLOUD_ON);
    if (!is_cloud_on) {
        memset(unseen_light_levels, UNSEEN_LIGHT_LEVEL, sizeof unseen_light_levels);
        return;
    }

    // The mean cloud level takes the place of the cloud shadows on unseen ground.
    int level_sum = 0;
    for (int entry_index = 0; entry_index < CLOUD_ENTRY_COUNT; entry_index++)
        level_sum += cloud_map[entry_index];
    float mean_level = (float)level_sum / CLOUD_ENTRY_COUNT;

    // As in the terrain vertex light (0x43b290), the whole cells of the cloud offset shift the
    // cloud map columns along map x, and its low byte blends each column with the next. A cloud
    // level of 0 is divided as 1; otherwise, the division by zero would give no finite light.
    uint32_t cloud_offset = (uint32_t)read_int(terrain, TERRAIN_CLOUD_OFFSET);
    uint32_t column_shift = cloud_offset >> CLOUD_STEP_SHIFT;
    int fraction = (int)(cloud_offset & CLOUD_FRACTION_MASK);
    for (int cloud_y = 0; cloud_y < CLOUD_MAP_SIDE; cloud_y++) {
        const uint8_t *cloud_row = &cloud_map[cloud_y * CLOUD_MAP_SIDE];
        uint8_t *light_row = &unseen_light_levels[cloud_y * CLOUD_MAP_SIDE];
        for (int cloud_x = 0; cloud_x < CLOUD_MAP_SIDE; cloud_x++) {
            uint32_t first_column = ((uint32_t)cloud_x + column_shift) & CLOUD_MAP_MASK;
            int first_level = cloud_row[first_column];
            int second_level = cloud_row[(first_column + 1) & CLOUD_MAP_MASK];
            int level_change = ((second_level - first_level) * fraction) >> CLOUD_STEP_SHIFT;
            int level = first_level + level_change;
            float light = UNSEEN_LIGHT_LEVEL * mean_level / fmaxf((float)level, 1);
            light_row[cloud_x] = (uint8_t)fminf(light + 0.5f, MAX_LEVEL);
        }
    }
}


// `update_shown_light` sets the light level of each cell and scales its true lightmap bytes by it
// into `shown_heightmap`. The light runs from the cell's entry in `unseen_light_levels` (cloud
// map entry at the cell coordinates modulo `CLOUD_MAP_SIDE`) for unseen ground up to full for
// seen ground, times the explored share, or times 1 while `is_unexplored_drawn_gray` is true.
// Cells whose light level stays the same are skipped.
static void update_shown_light(void) {
    bool is_gray_only = is_unexplored_drawn_gray();
    for (int cell_y = 0; cell_y < MAP_SIDE_CELLS; cell_y++) {
        int cloud_y = cell_y & CLOUD_MAP_MASK;
        const uint8_t *unseen_row = &unseen_light_levels[cloud_y * CLOUD_MAP_SIDE];
        for (int cell_x = 0; cell_x < MAP_SIDE_CELLS; cell_x++) {
            int cell_index = cell_y * MAP_SIDE_CELLS + cell_x;
            int seen = seen_levels[cell_index];
            int unseen_light = unseen_row[cell_x & CLOUD_MAP_MASK];
            int view_light = (unseen_light * (MAX_LEVEL - seen) + MAX_LEVEL * seen) / MAX_LEVEL;
            int explored = is_gray_only ? MAX_LEVEL : explored_levels[cell_index];
            int light = explored * view_light / MAX_LEVEL;
            if (light == light_levels[cell_index])
                continue;
            light_levels[cell_index] = (uint8_t)light;
            int byte_index = cell_index * MAP_CELL_BYTES;
            for (int byte_offset = CELL_HEIGHT + 1; byte_offset < MAP_CELL_BYTES; byte_offset++) {
                int true_light = source_heightmap[byte_index + byte_offset];
                shown_heightmap[byte_index + byte_offset] =
                    (uint8_t)(true_light * light / MAX_LEVEL);
            }
        }
    }
}


// `find_model_target_light` returns the light level that the models of the cell `cell_index`
// fade to: black while unexplored, then the unseen light or full light, switched at half level.
// While `is_unexplored_drawn_gray` is true, unexplored cells get the unseen light instead.
static uint8_t find_model_target_light(int cell_index) {
    if (explored_levels[cell_index] < HALF_LEVEL && !is_unexplored_drawn_gray())
        return UNEXPLORED_LIGHT;
    return seen_levels[cell_index] < HALF_LEVEL ? UNSEEN_LIGHT_LEVEL : MAX_LEVEL;
}


// `find_faded_model_light` returns the model light level of the cell `cell_index` at the game
// clock time `now_seconds`, blended linearly from the fade start light to the target light.
static float find_faded_model_light(int cell_index, float now_seconds) {
    float elapsed_seconds = now_seconds - model_fade_start_seconds[cell_index];
    float fade_share = clamp_float(elapsed_seconds / MODEL_FADE_SECONDS, 0, 1);
    int start_light = model_fade_start_lights[cell_index];
    int target_light = model_target_lights[cell_index];
    return start_light + (target_light - start_light) * fade_share;
}


// `update_model_fades` starts a new fade at `now_seconds` in each cell whose target light
// changed. After a reset, every cell starts at its target light instead.
static void update_model_fades(float now_seconds) {
    bool is_reset = is_model_fade_reset_pending;
    for (int cell_index = 0; cell_index < MAP_CELL_COUNT; cell_index++) {
        uint8_t target_light = find_model_target_light(cell_index);
        if (target_light == model_target_lights[cell_index] && !is_reset)
            continue;
        // A fade whose target changes midway continues from its current light, without a jump.
        float start_light = target_light;
        if (!is_reset)
            start_light = find_faded_model_light(cell_index, now_seconds);
        model_fade_start_lights[cell_index] = (uint8_t)(start_light + 0.5f);
        model_target_lights[cell_index] = target_light;
        model_fade_start_seconds[cell_index] = now_seconds;
    }
    is_model_fade_reset_pending = false;
}


// `interpolate_level` returns the level of `levels` at the map position (`x`, `y`), blended
// bilinearly between the 4 cells around it, as a share from 0 to 1. Positions off the map get 0.
static float interpolate_level(const uint8_t *levels, float x, float y) {
    float cell_x_position = x / MAP_CELL_METERS;
    float cell_y_position = y / MAP_CELL_METERS;
    int cell_x = (int)floorf(cell_x_position);
    int cell_y = (int)floorf(cell_y_position);
    bool is_inside_x = cell_x >= 0 && cell_x + 1 < MAP_SIDE_CELLS;
    bool is_inside_y = cell_y >= 0 && cell_y + 1 < MAP_SIDE_CELLS;
    if (!is_inside_x || !is_inside_y)
        return 0;
    float x_weight = cell_x_position - cell_x;
    float y_weight = cell_y_position - cell_y;
    const uint8_t *low_row = &levels[cell_y * MAP_SIDE_CELLS + cell_x];
    const uint8_t *high_row = &low_row[MAP_SIDE_CELLS];
    float low_level = low_row[0] + (low_row[1] - low_row[0]) * x_weight;
    float high_level = high_row[0] + (high_row[1] - high_row[0]) * x_weight;
    return (low_level + (high_level - low_level) * y_weight) / MAX_LEVEL;
}


// `is_unseen_ground` tells whether no unit of the team sees the map position (`x`, `y`) in the
// current frame. Positions off the map count as unseen.
static bool is_unseen_ground(float x, float y) {
    return interpolate_level(seen_levels, x, y) * MAX_LEVEL < HALF_LEVEL;
}


// `are_teams_allied` tells whether the game's alliance test (0x4e6840) counts the team bytes at
// `team` and `other_team` as allied.
static bool are_teams_allied(const void *team, const void *other_team) {
    IsAlliedTeamFunction is_allied_team = (IsAlliedTeamFunction)IS_ALLIED_TEAM_ADDRESS;
    return is_allied_team(team, other_team) != 0;
}


// `find_player_team` returns the team of the local player, or NULL without a session or a player
// in the in-game interface.
static const void *find_player_team(void) {
    const void *client = read_pointer((const void *)SESSION_CLIENT_POINTER_ADDRESS, 0);
    const void *session = client ? read_pointer(client, CLIENT_SESSION) : NULL;
    const void *game_interface = session ? read_pointer(session, SESSION_INTERFACE) : NULL;
    const void *player = game_interface ? read_pointer(game_interface, INTERFACE_PLAYER) : NULL;
    return player ? get_field_address(player, PLAYER_TEAM) : NULL;
}


// `is_animal_type` tells whether the unit type `type` is an animal (`TYPE_ANIMAL_KIND`).
static bool is_animal_type(const void *type) {
    return read_byte(type, TYPE_ANIMAL_KIND) != 0;
}


// `is_seeing_unit` tells whether a squad member reveals the ground around it: it must be alive,
// active, not carried in a vehicle, and not an animal. The animals are on a team allied to every
// team; otherwise, they would reveal the ground around them to every player.
static bool is_seeing_unit(const void *entity) {
    bool is_alive = read_byte(entity, ENTITY_ALIVE) != 0;
    bool is_active = read_byte(entity, ENTITY_ACTIVE) != 0;
    bool is_carried = read_pointer(entity, ENTITY_CARRIER) != NULL;
    bool is_animal = is_animal_type(read_pointer(entity, ENTITY_TYPE));
    return is_alive && is_active && !is_carried && !is_animal;
}


// `reveal_allied_units` reveals a circle of the view range around each seeing unit of the squads
// of `team` and of its allied teams. It returns the bit mask of the teams with seeing units, one
// bit per team byte, and logs it when it changes.
static unsigned reveal_allied_units(uint8_t team) {
    // The game sight test of a client passes when an allied client sees the target (0x4f55c0),
    // through the same alliance test on the team byte of each client (docs/game/aiming.md).
    unsigned revealing_team_mask = 0;
    for (int slot_index = 0; slot_index < MAX_SQUADS; slot_index++) {
        const void *squad_object = get_game_squad(slot_index);
        if (!squad_object || !are_teams_allied(get_squad_team(squad_object), &team))
            continue;
        int member_count;
        void **members = get_members(squad_object, &member_count);
        for (int member_index = 0; member_index < member_count; member_index++) {
            const void *entity = members[member_index];
            if (!is_seeing_unit(entity))
                continue;
            revealing_team_mask |= 1u << read_byte(squad_object, SQUAD_TEAM);
            const void *type_object = read_pointer(entity, ENTITY_TYPE);
            float view_range = read_float(type_object, TYPE_VIEW_RANGE);
            float x = read_float(entity, ENTITY_X);
            float y = read_float(entity, ENTITY_Y);
            reveal_circle(x, y, view_range);
        }
    }

    // A log line only when the revealing teams change; a line per frame would flood the log.
    if (revealing_team_mask != logged_team_mask) {
        write_log("fog of war: teams that reveal the ground (bits): 0x%x, player team %d",
                  revealing_team_mask, team);
        logged_team_mask = revealing_team_mask;
    }
    return revealing_team_mask;
}


// `reveal_drop_zones` reveals the ground within `LANDING_REVEAL_METERS` of each drop zone of
// `team`, and logs the zone count when it changes.
static void reveal_drop_zones(uint8_t team) {
    V2 zone_points[MAX_DROP_ZONES];
    int zone_count = find_drop_zones(team, zone_points, MAX_DROP_ZONES);
    static int logged_zone_count = -1;      // -1: no count logged yet
    if (zone_count != logged_zone_count) {
        write_log("fog of war: %d drop zones of team %d revealed", zone_count, team);
        logged_zone_count = zone_count;
    }
    for (int zone_index = 0; zone_index < zone_count; zone_index++) {
        V2 point = zone_points[zone_index];
        reveal_circle(point.x, point.y, LANDING_REVEAL_METERS);
    }
}


// TEMPORARY landing delay test; remove after the test. For `LANDING_TEST_SECONDS` after the last
// drop order, `reveal_landing_points` logs the special object container once per
// `LANDING_TEST_LOG_SECONDS`. `landing_test_order_seconds` holds the game clock at the drop
// order, -1 before the first one.
#define LANDING_TEST_SECONDS 12.0
#define LANDING_TEST_LOG_SECONDS 1.0
static double landing_test_order_seconds = -1;


// `reveal_landing_points` reveals the ground within `LANDING_REVEAL_METERS` of the landing point
// of each game dropship of `team` that has not set its squads down yet.
static void reveal_landing_points(uint8_t team) {
    V2 landing_points[MAX_LANDING_DROPSHIPS];
    int point_count = find_landing_game_dropships(team, landing_points, MAX_LANDING_DROPSHIPS);
    // TEMPORARY landing delay test: logs each change of the landing point count. Remove after the
    // test.
    static int logged_point_count;
    if (point_count != logged_point_count) {
        write_log("landing test: %d landing points at t %.2f s", point_count, get_game_clock());
        logged_point_count = point_count;
    }
    static double last_container_log_seconds;
    double now_seconds = get_game_clock();
    bool is_after_order = landing_test_order_seconds >= 0 &&
                          now_seconds - landing_test_order_seconds < LANDING_TEST_SECONDS;
    if (is_after_order && now_seconds - last_container_log_seconds >= LANDING_TEST_LOG_SECONDS) {
        write_log("landing test: player team %d at t %.2f s", team, now_seconds);
        log_landing_test_container();
        last_container_log_seconds = now_seconds;
    }
    for (int point_index = 0; point_index < point_count; point_index++) {
        V2 point = landing_points[point_index];
        reveal_circle(point.x, point.y, LANDING_REVEAL_METERS);
    }
}


// `collect_unseen_unit_models` lists in `unseen_unit_models` the models of the animals and of the
// units outside `team` and its allied teams whose shown position lies on unseen ground. It lists
// the models of all buildings, of any team, in `building_models`, and of all other units in
// `unit_models`.
static void collect_unseen_unit_models(uint8_t team) {
    void *const *entities = (void *const *)CLIENT_ENTITY_TABLE_ADDRESS;
    unseen_unit_model_count = 0;
    building_model_count = 0;
    unit_model_count = 0;
    for (int entity_id = 0; entity_id < CLIENT_ENTITY_COUNT; entity_id++) {
        const void *entity = entities[entity_id];
        if (!entity)
            continue;
        const void *type = read_pointer(entity, CLIENT_ENTITY_TYPE);
        void *model = read_pointer(entity, CLIENT_ENTITY_MODEL);
        if (!type || !model)
            continue;
        if (read_int(type, TYPE_MOVER_TYPE) == MOVER_TYPE_BUILDING) {
            building_models[building_model_count++] = model;
            continue;
        }
        unit_models[unit_model_count++] = model;
        bool is_allied = are_teams_allied(get_field_address(entity, CLIENT_ENTITY_TEAM), &team);
        if (is_allied && !is_animal_type(type))
            continue;
        const float *position = get_field_address(entity, CLIENT_ENTITY_SHOWN_POSITION);
        if (is_unseen_ground(position[0], position[SHOWN_POSITION_Y]))
            unseen_unit_models[unseen_unit_model_count++] = model;
    }
}


// `note_moving_dropship_models` adds the ship and shadow models of one dropship to the noted
// models. When the list is full, it leaves both out, and they follow the fog.
void note_moving_dropship_models(void *ship_model, void *shadow_model) {
    if (noted_dropship_model_count + 2 > MAX_DROPSHIP_MODELS)
        return;
    noted_dropship_models[noted_dropship_model_count++] = ship_model;
    noted_dropship_models[noted_dropship_model_count++] = shadow_model;
}


// `note_fog_frame` updates the explored and seen cells, the shown light, and the model lists of
// `collect_unseen_unit_models` once per frame during a mission. Outside a mission,
// or without a terrain or a local player, `is_fog_ready` stays clear, and the draws show
// everything.
void note_fog_frame(bool is_mission) {
    // The draws of this frame show the dropship models noted since the last call. This also
    // runs outside a mission; otherwise, the noted list would keep the models of older frames.
    memcpy(dropship_models, noted_dropship_models, sizeof dropship_models);
    dropship_model_count = noted_dropship_model_count;
    noted_dropship_model_count = 0;
    is_fog_ready = false;
    if (!is_mission)
        return;
    const void *terrain = find_terrain();
    const uint8_t *heightmap = terrain ? read_pointer(terrain, TERRAIN_HEIGHTMAP) : NULL;
    const void *player_team = find_player_team();
    if (!heightmap || !player_team)
        return;
    prepare_shown_heightmap(heightmap);
    // The seen levels hold only the current frame, unlike the explored levels.
    memset(seen_levels, 0, sizeof seen_levels);
    uint8_t team = read_byte(player_team, 0);
    fog_team = team;
    unsigned revealing_team_mask = reveal_allied_units(team);
    // The ground around the drop zones of the team counts as seen from the mission start until a
    // unit of the team sees. Without it, that ground would stay black before the squads are
    // deployed.
    if (!(revealing_team_mask & (1u << team)))
        reveal_drop_zones(team);
    reveal_landing_points(team);
    // With `fog_of_war_gray` off, every explored cell counts as seen. Explored ground then looks
    // as in the game without fog of war: fully lit, with cloud shadows, and with the enemy units
    // and tracks on it.
    if (!fog_config->is_fog_of_war_gray_on)
        memcpy(seen_levels, explored_levels, sizeof seen_levels);
    update_unseen_light_levels(terrain);
    update_shown_light();
    // While `fog_of_war_fade` is off, the fades are not updated. Without the reset, turning the
    // setting on would fade every model from the light that it had when the setting went off.
    if (fog_config->is_fog_of_war_fade_on)
        update_model_fades((float)get_game_clock());
    else
        is_model_fade_reset_pending = true;
    collect_unseen_unit_models(team);
    is_fog_ready = true;
}


// `hook_draw_terrain` draws the terrain from `shown_heightmap`, which it puts in place of the
// true heightmap for the length of the draw. A terrain with another heightmap than the one of
// the explored cells is drawn unchanged.
static void THISCALL hook_draw_terrain(void *terrain, void *view, void *model_tree) {
    const uint8_t *heightmap = read_pointer(terrain, TERRAIN_HEIGHTMAP);
    bool is_current_map = is_fog_ready && heightmap == source_heightmap;
    bool is_fog_shown = fog_config->is_fog_of_war_on && is_current_map;
    double profile_start = profile_now_debug();
    profile_mark_scene_start_debug(profile_start);
    if (!is_fog_shown) {
        original_draw_terrain(terrain, view, model_tree);
        profile_add_debug(PROFILE_TERRAIN_DRAW, profile_start);
        return;
    }

    // `read_true_heightmap` returns `swapped_heightmap` while the terrain holds the copy.
    uint8_t **heightmap_field = get_field_address(terrain, TERRAIN_HEIGHTMAP);
    swapped_heightmap = heightmap;
    *heightmap_field = shown_heightmap;
    original_draw_terrain(terrain, view, model_tree);
    *heightmap_field = (uint8_t *)heightmap;
    swapped_heightmap = NULL;
    profile_add_debug(PROFILE_TERRAIN_DRAW, profile_start);
}


// `read_true_heightmap` returns the heightmap of the map, also during the terrain draw, while
// the terrain holds `shown_heightmap`.
const uint8_t *read_true_heightmap(const void *terrain) {
    if (swapped_heightmap)
        return swapped_heightmap;
    return read_pointer(terrain, TERRAIN_HEIGHTMAP);
}


// `is_ground_explored` compares the explored level, interpolated between the cells around the
// position, with one half.
bool is_ground_explored(float x, float y) {
    if (!is_fog_active())
        return true;
    return interpolate_level(explored_levels, x, y) * MAX_LEVEL >= HALF_LEVEL;
}


// `find_fog_light_factor` blends the light levels of the cells around the map position (`x`,
// `y`), and returns 1 while the fog of war is off or not ready.
float find_fog_light_factor(float x, float y) {
    if (!is_fog_active())
        return 1;
    return interpolate_level(light_levels, x, y);
}


// `find_cloudless_fog_light` returns the share of its light that the ground at the map position
// (`x`, `y`) keeps, as in `update_shown_light` but with `UNSEEN_LIGHT_LEVEL` on all unseen
// ground. Like that function, it counts all ground as explored while `is_unexplored_drawn_gray`
// is true. It returns 1 while the fog of war is off or not ready.
float find_cloudless_fog_light(float x, float y) {
    if (!is_fog_active())
        return 1;
    float explored_share = 1;
    if (!is_unexplored_drawn_gray())
        explored_share = interpolate_level(explored_levels, x, y);
    float seen_share = interpolate_level(seen_levels, x, y);
    float unseen_share = (float)UNSEEN_LIGHT_LEVEL / MAX_LEVEL;
    return explored_share * (unseen_share + (1 - unseen_share) * seen_share);
}


// `find_fog_seen_share` returns the seen level at the map position (`x`, `y`) as a share from 0
// to 1, and 0 while the fog of war is off or not ready.
float find_fog_seen_share(float x, float y) {
    if (!is_fog_active())
        return 0;
    return interpolate_level(seen_levels, x, y);
}


// `find_shown_seen_share` returns the seen level at the map position (`x`, `y`) as a share from
// 0 to 1, and 1 while the fog of war is off or not ready. The grass gust sheen then keeps its
// seen-ground look on all ground, unlike the minimap brightening (`find_fog_seen_share`).
float find_shown_seen_share(float x, float y) {
    if (!is_fog_active())
        return 1;
    return interpolate_level(seen_levels, x, y);
}


// `is_unit_hidden_by_fog` tells whether the fog of war hides a unit of the team byte `unit_team`
// and the type object `unit_type` at the map position (`x`, `y`): the unit is an animal or is not
// allied with the local player's team, and stands on ground that the team does not see.
bool is_unit_hidden_by_fog(uint8_t unit_team, const void *unit_type, float x, float y) {
    if (!is_fog_active())
        return false;
    bool is_allied = are_teams_allied(&unit_team, &fog_team) && !is_animal_type(unit_type);
    return !is_allied && is_unseen_ground(x, y);
}


// `is_model_in_list` tells whether `model` is among the `model_count` models of `models`.
static bool is_model_in_list(void *const *models, int model_count, const void *model) {
    for (int model_index = 0; model_index < model_count; model_index++) {
        if (models[model_index] == model)
            return true;
    }
    return false;
}


// `find_switched_light_step` writes whether the ground at the map position (`x`, `y`) is drawn
// as explored, and the light step of a model there without a fade. While
// `is_unexplored_drawn_gray` is true, all ground is drawn as explored.
static void find_switched_light_step(float x, float y, bool *is_explored, uint8_t *light_step) {
    *is_explored = is_unexplored_drawn_gray() || is_ground_explored(x, y);
    // The explored and seen levels rise over the soft fog edge, and the seen levels change as the
    // units move. A model lit by these levels would brighten in steps and flicker while a unit
    // uncovers it. Its light switches at once instead: black while unexplored, then the unseen
    // light or full light.
    float unseen_share = (float)UNSEEN_LIGHT_LEVEL / MAX_LEVEL;
    uint8_t unseen_step = (uint8_t)(unseen_share * FULL_LIGHT_STEP + 0.5f);
    uint8_t lit_step = is_unseen_ground(x, y) ? unseen_step : FULL_LIGHT_STEP;
    *light_step = *is_explored ? lit_step : 0;
}


// `find_faded_light_step` writes whether the ground at the map position (`x`, `y`) is explored,
// and the current light step of the fade in the map cell nearest to it. Positions off the map
// count as unexplored and black.
static void find_faded_light_step(float x, float y, bool *is_explored, uint8_t *light_step) {
    *is_explored = false;
    *light_step = 0;
    int cell_x = (int)lrintf(x / MAP_CELL_METERS);
    int cell_y = (int)lrintf(y / MAP_CELL_METERS);
    bool is_inside_x = cell_x >= 0 && cell_x < MAP_SIDE_CELLS;
    bool is_inside_y = cell_y >= 0 && cell_y < MAP_SIDE_CELLS;
    if (!is_inside_x || !is_inside_y)
        return;
    int cell_index = cell_y * MAP_SIDE_CELLS + cell_x;
    float light = find_faded_model_light(cell_index, (float)get_game_clock());
    // A model on newly explored ground counts as explored from the fade start, and a building
    // there then fades in from black.
    *is_explored = model_target_lights[cell_index] != UNEXPLORED_LIGHT;
    *light_step = (uint8_t)(light * FULL_LIGHT_STEP / MAX_LEVEL + 0.5f);
}


// `find_ground_light_step` writes whether the ground at the map position (`x`, `y`) is explored,
// and the light step of a model there, faded while the `fog_of_war_fade` setting is on.
static void find_ground_light_step(float x, float y, bool *is_explored, uint8_t *light_step) {
    if (fog_config->is_fog_of_war_fade_on)
        find_faded_light_step(x, y, is_explored, light_step);
    else
        find_switched_light_step(x, y, is_explored, light_step);
}


// `find_static_model_light_share` returns the light step of `find_ground_light_step` as a share
// of full light. It ignores the explored state, as only buildings are left out on unexplored
// ground.
float find_static_model_light_share(float x, float y) {
    if (!is_fog_active())
        return 1;
    bool is_explored;
    uint8_t light_step;
    find_ground_light_step(x, y, &is_explored, &light_step);
    return (float)light_step / FULL_LIGHT_STEP;
}


// `find_model_light_step` returns the light step of `model` from the fog state of the ground
// under it, faded from the nearest map cell with `fog_of_war_fade` on, or `NO_LIGHT_STEP` for a
// hidden model. `is_scene_list` tells whether the model is in the scene model list.
static uint8_t find_model_light_step(const void *model, bool is_scene_list) {
    float x = read_float(model, MODEL_X);
    float y = read_float(model, MODEL_MAP_Y);
    bool is_explored;
    uint8_t light_step;
    find_ground_light_step(x, y, &is_explored, &light_step);
    // Dropships that land, stand, or take off show at full light on any ground, even unexplored.
    if (is_model_in_list(dropship_models, dropship_model_count, model))
        return FULL_LIGHT_STEP;
    // Buildings are client entities, unlike the other static props. A black building on
    // unexplored ground would show where the enemy built, and it gets no light step.
    if (!is_scene_list) {
        bool is_building = is_model_in_list(building_models, building_model_count, model);
        return is_explored || !is_building ? light_step : NO_LIGHT_STEP;
    }

    // The scene model draw (0x42a750) lights each model by the true lightmap under it (0x43ae90
    // on the terrain). Without a light step, the animated props and buildings on unseen ground
    // would show at full light. The shown units stand on seen ground and keep the game's light.
    bool is_unseen_unit = is_model_in_list(unseen_unit_models, unseen_unit_model_count, model);
    if (!is_explored || is_unseen_unit)
        return NO_LIGHT_STEP;
    bool is_unit = is_model_in_list(unit_models, unit_model_count, model);
    return is_unit ? FULL_LIGHT_STEP : light_step;
}


// `dim_color` scales the red, green, and blue bytes of the diffuse color `argb` by the share of
// full light that `light_step` gives, and keeps its alpha.
static uint32_t dim_color(uint32_t argb, int light_step) {
    uint32_t dimmed = argb & ALPHA_MASK;
    for (int shift = 0; shift < ALPHA_SHIFT; shift += COLOR_CHANNEL_BITS) {
        uint32_t channel = (argb >> shift) & COLOR_CHANNEL_MASK;
        dimmed |= (channel * light_step / FULL_LIGHT_STEP) << shift;
    }
    return dimmed;
}


// `hook_draw_polygon` draws the polygon of the clipper in place of slot 37, with its diffuse
// colors dimmed to `polygon_light_step`. At full light, slot 37 draws the polygon unchanged.
static void THISCALL hook_draw_polygon(void *renderer) {
    void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    int vertex_count = read_int(settings, SETTINGS_POLYGON_VERTEX_COUNT);
    bool is_dimmed = polygon_light_step < FULL_LIGHT_STEP;
    // A count outside the pointer array would read past it and overflow `dimmed_vertices`.
    bool is_count_valid = vertex_count > 0 && vertex_count <= MAX_POLYGON_VERTICES;
    if (!is_dimmed || !is_count_valid) {
        original_draw_polygon(renderer);
        return;
    }

    // Like slot 37, the hook draws the copied vertices as one triangle fan through the device.
    void *const *vertex_pointers = get_field_address(settings, SETTINGS_POLYGON_VERTICES);
    for (int vertex_index = 0; vertex_index < vertex_count; vertex_index++) {
        PolygonVertex *vertex = &dimmed_vertices[vertex_index];
        memcpy(vertex, vertex_pointers[vertex_index], sizeof *vertex);
        vertex->diffuse = dim_color(vertex->diffuse, polygon_light_step);
    }
    IDirect3DDevice7 *device = read_pointer(renderer, RENDERER_DEVICE);
    device->lpVtbl->DrawPrimitive(device, D3DPT_TRIANGLEFAN, POLYGON_VERTEX_FORMAT,
                                  dimmed_vertices, (DWORD)vertex_count, 0);
}


// `sort_models_by_light` copies the shown models among the `model_count` models of `models` into
// `shown_models`, grouped by their light step (`find_model_light_step`), from black to full
// light. Group `step` starts at `step_starts[step]` and holds `step_counts[step]` models.
static void sort_models_by_light(void **models, int model_count, bool is_scene_list,
                                 int *step_starts, int *step_counts) {
    for (int step = 0; step < LIGHT_STEP_COUNT; step++)
        step_counts[step] = 0;
    for (int model_index = 0; model_index < model_count; model_index++) {
        uint8_t step = find_model_light_step(models[model_index], is_scene_list);
        model_light_steps[model_index] = step;
        if (step != NO_LIGHT_STEP)
            step_counts[step]++;
    }

    // A counting sort: each group starts after the groups of the darker steps, and the models
    // keep their list order within a group.
    int shown_count = 0;
    for (int step = 0; step < LIGHT_STEP_COUNT; step++) {
        step_starts[step] = shown_count;
        shown_count += step_counts[step];
    }
    int next_indexes[LIGHT_STEP_COUNT];
    memcpy(next_indexes, step_starts, sizeof next_indexes);
    for (int model_index = 0; model_index < model_count; model_index++) {
        uint8_t step = model_light_steps[model_index];
        if (step != NO_LIGHT_STEP)
            shown_models[next_indexes[step]++] = models[model_index];
    }
}


// `draw_models_by_light` draws the settings model list at `models_offset`, with its count at
// `count_offset`, through `draw_models`. Each model is dimmed by its light step, and the hidden
// models are left out (`find_model_light_step`, with `is_scene_list`).
static void draw_models_by_light(DrawModelListFunction draw_models, void *view, int count_offset,
                                 int models_offset, bool is_scene_list) {
    void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    int model_count = read_int(settings, count_offset);
    if (!is_fog_active() || model_count > MAX_SHOWN_MODELS) {
        draw_models(view);
        return;
    }

    void **models = read_pointer(settings, models_offset);
    int step_starts[LIGHT_STEP_COUNT];
    int step_counts[LIGHT_STEP_COUNT];
    sort_models_by_light(models, model_count, is_scene_list, step_starts, step_counts);

    // One draw per light step, with the step in `polygon_light_step` and the step's model group
    // in place of the game's list. Full light and the full list are put back after the last draw.
    // The scene model list keeps its models from frame to frame, and would otherwise lose the
    // hidden ones.
    for (int step = 0; step < LIGHT_STEP_COUNT; step++) {
        if (step_counts[step] == 0)
            continue;
        polygon_light_step = (uint8_t)step;
        write_pointer(settings, models_offset, &shown_models[step_starts[step]]);
        write_int(settings, count_offset, step_counts[step]);
        draw_models(view);
    }
    polygon_light_step = FULL_LIGHT_STEP;
    write_pointer(settings, models_offset, models);
    write_int(settings, count_offset, model_count);
}


// `draw_dimmed_static_models` draws the static models through `draw_models`, the original lit
// model draw, dimmed by the light of the ground under them, and leaves out the buildings on
// unexplored ground. The grass hook on the lit model draw (0x42a2e0) calls it; a second hook on
// that address would copy the jump of the first into its trampoline.
void draw_dimmed_static_models(DrawModelListFunction draw_models, void *view) {
    draw_models_by_light(draw_models, view, SETTINGS_STATIC_MODEL_COUNT, SETTINGS_STATIC_MODELS,
                         false);
}


// `hook_draw_scene_models` hides the animated props and entity models on unexplored ground, and
// the enemy units and animals on ground that no unit of the local player's team sees. It dims the
// shown animated props and buildings by the ground light.
static void hook_draw_scene_models(void *view) {
    double profile_start = profile_now_debug();
    draw_models_by_light(original_draw_scene_models, view, SETTINGS_SCENE_MODEL_COUNT,
                         SETTINGS_SCENE_MODELS, true);
    profile_add_debug(PROFILE_SCENE_MODELS, profile_start);
}


// TEMPORARY landing delay test; remove after the test. The drop mode click (0x4d2330) fills the
// drop order through a game function (0x4b8ad0, thiscall: interface, order; `ret 4`). The hook
// replaces its first 8 bytes, `push esi; mov esi, ecx; push edi; mov edi, [esp + 0xc]`. The
// order holds the dropship name at `+0x3c` and the zone name at `+0x40` (docs/game/dropships.md).
#define FILL_DROP_ORDER_ADDRESS 0x4b8ad0
#define FILL_DROP_ORDER_STOLEN_BYTES 8
#define DROP_ORDER_ZONE_NAME 0x40

typedef void(THISCALL *FillDropOrderFunction)(void *game_interface, void *order);

static FillDropOrderFunction original_fill_drop_order;


// `hook_fill_drop_order` fills the drop order as the game does, then keeps the game clock in
// `landing_test_order_seconds` and logs the zone name and the game clock.
static void THISCALL hook_fill_drop_order(void *game_interface, void *order) {
    original_fill_drop_order(game_interface, order);
    landing_test_order_seconds = get_game_clock();
    const GameString *zone_name = get_field_address(order, DROP_ORDER_ZONE_NAME);
    write_log("landing test: drop order for zone %s at t %.2f s",
              zone_name->text ? zone_name->text : "?", get_game_clock());
}


// `note_fog_map_loaded` runs at each map load and has the next mission frame clear the explored
// cells. A check of the heightmap address alone would miss a new map whose heightmap is at the
// address of the last one.
void note_fog_map_loaded(void) {
    is_reset_pending = true;
}


// `install_fog_hook` hooks the terrain draw, the scene model draw, the polygon draw of slot 37,
// and the drop order fill for the landing test. Each draw whose hook fails shows everything, and
// the log says what stays visible.
void install_fog_hook(InstallHookFunction install_hook, const ModConfig *config) {
    fog_config = config;
    original_draw_terrain = install_hook(TERRAIN_DRAW_ADDRESS, TERRAIN_DRAW_STOLEN_BYTES,
                                         (const void *)hook_draw_terrain);
    if (!original_draw_terrain)
        write_log("hook of the terrain draw failed: no fog of war");
    original_draw_scene_models = install_hook(SCENE_MODEL_DRAW_ADDRESS, MODEL_DRAW_STOLEN_BYTES,
                                              (const void *)hook_draw_scene_models);
    if (!original_draw_scene_models)
        write_log("hook of the scene model draw failed: entity models and animated props shown "
                  "on unexplored ground");
    original_draw_polygon = install_hook(POLYGON_DRAW_ADDRESS, POLYGON_DRAW_STOLEN_BYTES,
                                         (const void *)hook_draw_polygon);
    if (!original_draw_polygon)
        write_log("hook of the polygon draw failed: props drawn at full light in the fog of war");
    original_fill_drop_order = install_hook(FILL_DROP_ORDER_ADDRESS, FILL_DROP_ORDER_STOLEN_BYTES,
                                            (const void *)hook_fill_drop_order);
}
