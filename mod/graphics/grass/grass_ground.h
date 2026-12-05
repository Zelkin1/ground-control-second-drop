#ifndef GRASS_GROUND_H
#define GRASS_GROUND_H

// The ground sampling for the grass draw and the cloud layer: it reads the game's terrain
// tables, averages the colors of the tile textures, and finds the color, grass density, light,
// height, and slope of the ground at a map position, and whether buildings cover it. It also
// reads the cloud levels and the environment light. The table formats are in
// docs/game/drawing.md, "Terrain".
// Map positions are in meters, with `x` toward the east edge and `y` toward the north edge.

#include <stdbool.h>
#include <stdint.h>

// One block of a tile texture. A block spans 1/32 of the texture width and height.
typedef struct {
    float red;        // average block color, 0 to 1
    float green;
    float blue;
    float road_share;        // road part of the block, 0 to 1; 0 outside road tiles
} GroundSample;

// The game's terrain tables of the loaded map, the cloud values that light the terrain, and the
// playfield square of the mission. Except for `terrain_grid`, the pointers point into game
// memory, and the game owns the tables.
typedef struct {
    const void *terrain;             // terrain object (settings `+0x850`)
    const uint8_t *tile_grid;        // 128x128 bytes, row by row: tile index and texture turn
    const uint8_t *heightmap;        // 512x512 cells of 4 bytes: height, then lightmap RGB
    const uint8_t *cloud_map;        // 128x128 cloud levels, row by row (terrain `+0xc`)
    int cloud_offset;                // cloud map scroll along map x, in 1/256 map cells
    float cloud_speed;               // cloud drift rate, in 12.5/256 map cells per second
    bool is_cloud_on;                // clouds option on (settings `+0x7e4`) and a cloud map
    float cloudless_level;           // cloud level while the clouds are off (0x6116ec), 0 to 1
    // 128x128 entries of 4 bytes (RGB, unused), column by column
    const uint8_t *added_light;
    int tile_count;        // number of tile names, and of tile textures
    // copy of the path search grid from the map load (mod-owned)
    const uint8_t *terrain_grid;
    float playfield_min_x;        // playfield square corner with the lowest x and y
    float playfield_min_y;
    float playfield_side;        // playfield square side in meters; 0 when no session is read
    // color table of the terrain draw (settings `+0x5c0`)
    const uint8_t *world_color_table;
    bool is_bump_on;        // bump mapping on (settings `+0x7dd`) with a bump texture
} GroundTables;

// `grass_clamp_unit` limits `value` to the range from 0 to 1.
static inline float grass_clamp_unit(float value) {
    if (value < 0)
        return 0;
    return value > 1 ? 1 : value;
}


// `grass_smooth_step` rises smoothly from 0 at `edge_start` to 1 at `edge_end`, and stays at
// those values outside the range. The two edges must differ.
static inline float grass_smooth_step(float edge_start, float edge_end, float value) {
    float position = grass_clamp_unit((value - edge_start) / (edge_end - edge_start));
    return position * position * (3 - 2 * position);
}


// `grass_read_ground_tables` fills `ground` from the game settings and the client session. It
// returns false when no map is loaded or a terrain table is missing.
bool grass_read_ground_tables(GroundTables *ground);

// `grass_read_session_playfield` overwrites the playfield square in `ground` with the one of
// `session`, a `CL_Session` object. Unlike `grass_read_ground_tables`, it does not need the client
// session global; during `CL_Session::SetupWorld` (0x4a1640), that global may not be set yet. The
// square is valid only after the game has read the .ENV file.
void grass_read_session_playfield(GroundTables *ground, const void *session);

// `grass_prepare_ground_samples` averages the tile textures when the map changed since the last
// call, or after `grass_note_ground_map_loaded`.
void grass_prepare_ground_samples(const GroundTables *ground);

// `grass_note_ground_map_loaded` makes the next `grass_prepare_ground_samples` call sample the
// tiles again, and the next `grass_prepare_terrain_grid_copy` call copy the terrain grid again.
// Without it, a new map with its terrain object at the old address would keep the old samples.
// `map_name` is the map file path; the bump texture `<map>BUMPMAP.TGA` lies next to it.
void grass_note_ground_map_loaded(const char *map_name);

// `grass_read_bump_texture_level` returns the mean level of the map bump texture, from 0 to 1, as
// of the last tile sampling. It returns 1 when the texture could not be read.
float grass_read_bump_texture_level(void);

// `grass_prepare_terrain_grid_copy` copies the live terrain grid once after each map load, and
// `grass_read_ground_tables` points the ground tables at the copy. Call it at each scene draw,
// also while the grass is off; otherwise, the copy could hold the blocked ground of a dropship
// called before the grass is turned on.
void grass_prepare_terrain_grid_copy(void);

// `grass_read_ground_version` returns a number that grows each time the tile samples or the
// terrain grid copy change. The grass block cache compares it with the version of its cached
// values; a different version marks them as old.
unsigned grass_read_ground_version(void);

// `grass_find_ground_sample` returns the tile texture block under the position, or NULL outside
// the tile grid or on a tile with an unreadable texture. It follows the texture turn.
const GroundSample *grass_find_ground_sample(const GroundTables *ground, float x, float y);

// `grass_find_lit_ground_density` returns the grass density, from 0 (none) to 1 (full), on the
// ground color of `sample` lit by `light` (red, green, and blue, from
// `grass_find_steady_ground_light`). Only the light color changes the result, not its
// brightness; a black light gives 0.
float grass_find_lit_ground_density(const GroundSample *sample, const float light[3]);

// `grass_find_ground_light` writes the red, green, and blue light of the ground at the position,
// from 0 to 1. Like the terrain draw, it lights each heightmap cell with the cloud level times the
// lightmap, plus the added light times `added_light_share`, and interpolates between the 4
// nearest cells. A share of 1 gives the light of the terrain draw.
void grass_find_ground_light(const GroundTables *ground, float x, float y, float added_light_share,
                             float light[3]);

// `grass_find_steady_ground_light` writes the lightmap light of `grass_find_ground_light`,
// without the added light and the cloud level. Weapon fire and explosions change the added light
// from frame to frame. The cloud level scales the 3 channels alike and does not change the light
// color.
void grass_find_steady_ground_light(const GroundTables *ground, float x, float y, float light[3]);

// `grass_find_ground_height` returns the ground height in meters at the position, and writes in
// `slope` the ground slope there (height change per meter). It splits each heightmap cell into
// the same two triangles as the game's ground height function (0x4e5e60).
float grass_find_ground_height(const GroundTables *ground, float x, float y, float *slope);

// `grass_is_blocked_ground` returns true when the position lies inside the playfield, on a cell
// that blocks every ground unit in the terrain grid of the map load: the ground under a building,
// or a cliff. Outside the playfield, where every cell blocks, it returns false.
bool grass_is_blocked_ground(const GroundTables *ground, float x, float y);

// The next functions read the cloud map, the heightmap, and the mission environment. The tree
// draw (trees.c) reads the environment light and sun direction with them.

// `grass_find_cloud_level` returns the cloud level, from 0 to 1, that the terrain draw multiplies
// with the lightmap of the heightmap cell (`cell_x`, `cell_y`), with the cloud map scrolled by
// `cloud_offset`. While the clouds option is off, it returns `cloudless_level`.
float grass_find_cloud_level(const GroundTables *ground, int cell_x, int cell_y);

// `grass_find_cloud_level_range` writes the lowest and the highest level of the whole cloud map,
// from 0 to 1. It reads `cloud_map`, and the pointer must be set.
void grass_find_cloud_level_range(const GroundTables *ground, float *lowest_level,
                                  float *highest_level);

// `grass_find_highest_ground` returns the height of the highest heightmap cell, in meters.
float grass_find_highest_ground(const GroundTables *ground);

// `grass_read_environment_light` writes the ambient and sun colors of the map environment, red,
// green, and blue from 0 to 1. It returns false, with both unchanged, when there is no client
// session.
bool grass_read_environment_light(float ambient[3], float sun[3]);
// `grass_read_environment_sun_direction` writes the sun direction vector of the map environment,
// as the 3 floats of the .ENV file. It returns false, with `direction` unchanged, when there is
// no client session.
bool grass_read_environment_sun_direction(float direction[3]);

#endif
