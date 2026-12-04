// Terrain renderer: with the `terrain_renderer` setting on, the mod draws the visible terrain
// tiles at full detail, with one indexed Direct3D draw per tile texture.
//
// The terrain draw of each frame walks a quadtree over the map. A hook on that walk wraps it, and
// a hook on the tile draw records each visible tile instead of drawing it. After the walk,
// `draw_collected_tiles` builds 5 x 5 vertices per tile with the game's vertex colors, fog and
// texture coordinates, and lets Direct3D project them to the screen positions that the game would
// compute. The game's detail steps and height blending at distance are left out. With the setting
// off, or with maps and settings that the renderer does not handle, the game draws the terrain
// itself. The game functions are described in docs/game/drawing.md, "Terrain". Addresses are
// locations in gc.exe.
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
#include <d3d.h>

#include "mod.h"
#include "game_object.h"
#include "../../interface/ui/ui_scale.h"

// The terrain draw (0x43b7a0) calls the quadtree walk once per frame. The walk calls the tile
// draw for each visible tile at level 2, after it binds the tile texture, and then walks the
// static models of the tile. Their first bytes: `push -1; push imm32` (7 bytes) for the walk, and
// `push ebp; mov ebp, esp; push -1; push imm32` (10 bytes) for the tile draw.
#define WALK_ADDRESS 0x43bae0
#define WALK_STOLEN_BYTES 7
#define TILE_DRAW_ADDRESS 0x43c4c0
#define TILE_DRAW_STOLEN_BYTES 10
#define TILE_LEVEL 2                                // quadtree level of a 4 x 4 cell tile
#define TILE_SIDE_CELLS 4
#define TILE_SIDE_VERTICES (TILE_SIDE_CELLS + 1)
#define TILE_VERTEX_COUNT (TILE_SIDE_VERTICES * TILE_SIDE_VERTICES)
#define CORNER_COUNT 4
#define CELL_TRIANGLE_CORNERS 6                     // 2 triangles per cell
#define TILE_INDEX_COUNT (TILE_SIDE_CELLS * TILE_SIDE_CELLS * CELL_TRIANGLE_CORNERS)
#define VERTEX_CELL_X 0x84                          // corner record: map cell x (int)
#define VERTEX_CELL_Y 0x88                          // corner record: map cell y (int)

#define SETTINGS_POINTER_ADDRESS 0x6a8094
#define SETTINGS_IS_CLOUD_ON 0x7e4                  // byte: cloud shadows on the terrain
#define RENDERER_POINTER_ADDRESS 0x6a8090
#define RENDERER_DEVICE 0x40                        // the `IDirect3DDevice7` of the renderer

// Terrain object fields (settings `+0x850`).
#define TERRAIN_TILE_GRID 4
#define TERRAIN_CLOUD_MAP 0xc
#define TERRAIN_HEIGHTMAP 0x10
#define TERRAIN_TILE_TEXTURES 0x18                  // array of game textures, by tile name index
#define TERRAIN_CLOUD_OFFSET 0x28
// Byte: the walk starts at level 9 while it is set, and at level 7 otherwise (TODO: confirm its
// meaning).
#define TERRAIN_IS_LEVEL_9_WALK 0x30
#define TERRAIN_ADDED_LIGHT 0x34
#define TILE_TEXTURE_BIND_SLOT 1                    // texture object method, no arguments

// The walk and the subdivision vertices (0x43b290) index the heightmap and the tile grid with
// shifts and masks read from these globals. The renderer uses fixed values, and handles only the
// maps of 512 x 512 cells with a tile grid of 128 x 128 tiles.
#define MAP_SHIFT_ADDRESS 0x66eda0
#define MAP_MASK_ADDRESS 0x6ad67c
#define GRID_SHIFT_ADDRESS 0x6ad670
#define GRID_MASK_ADDRESS 0x6ad674
#define MAP_SHIFT 9
#define MAP_MASK 511
#define GRID_SHIFT 7
#define GRID_MASK 127
#define TILE_GRID_SIDE 128
#define MAP_CELL_BYTES 4                            // height, then lightmap red, green, blue
#define MAP_CELL_LIGHTMAP 1                         // byte offset of the lightmap red
#define MAP_CELL_METERS 12.5f
#define TILE_NAME_MASK 0x3f                         // grid byte bits 0 to 5: tile name index
#define MAX_TILE_TEXTURES 64

// The subdivision vertices take min(255, cloud level x lightmap byte + added light byte) for each
// color channel. The cloud level comes from row y & 127 of the cloud map (128 x 128 bytes),
// interpolated along x with the cloud offset in 1/256 cells; with clouds off, it is the constant
// at 0x6116ec. The tile draw converts each channel through the color table (`[0x6ade00]`), takes
// the fog color from the fog table at index round(`[0x6ad9ec]` x w), at most 255, and scales the
// texture coordinates (docs/game/drawing.md, "Polygon pipeline").
#define CLOUD_MAP_SIDE 128
#define CLOUD_MAP_MASK 127
#define CLOUD_STEP_SHIFT 8                          // cloud offset steps per cell: 1 << 8
#define CLOUD_FRACTION_MASK 0xff
#define CLOUDLESS_LEVEL_ADDRESS 0x6116ec            // float, 150 / 255
#define ADDED_LIGHT_SIDE 128
#define ADDED_LIGHT_MASK 127
#define MAX_COLOR_LEVEL 255.0f
#define COLOR_CHANNEL_COUNT 3                       // red, green, blue
#define RED_CHANNEL_SHIFT 16                        // bit position of red in a D3D color
#define CHANNEL_BITS 8
#define COLOR_TABLE_POINTER_ADDRESS 0x6ade00
#define FOG_SCALE_ADDRESS 0x6ad9ec
#define FOG_TABLE_ADDRESS 0x6ad9f0                  // 256 colors, from renderer slot 21
#define FOG_TABLE_LAST_INDEX 255
#define TEXTURE_U_SCALE_ADDRESS 0x66edcc
#define TEXTURE_V_SCALE_ADDRESS 0x66edd0
#define OPAQUE_ALPHA 0xff000000u

// The walk copies the camera matrix (view `+0x474`) to 0x6ad5a8. It works on row vectors:
// clip point = (x, height, y, 1) x matrix. The tile draw projects each clip point to screen
// x = `[0x6addfc]` x / w + `[0x6addf8]`, screen y = `[0x6addf4]` y / w + `[0x6addf0]`, and
// depth = 0.98 z / w (double at 0x6116c8).
#define CAMERA_MATRIX_ADDRESS 0x6ad5a8
#define SCREEN_X_SCALE_ADDRESS 0x6addfc
#define SCREEN_X_OFFSET_ADDRESS 0x6addf8
#define SCREEN_Y_SCALE_ADDRESS 0x6addf4
#define SCREEN_Y_OFFSET_ADDRESS 0x6addf0
#define DEPTH_SCALE_ADDRESS 0x6116c8
#define MATRIX_SIDE 4
#define MATRIX_W_COLUMN 3                           // the column that gives the clip w

// Untransformed vertices with two texture coordinate pairs: one for the tile texture, and one for
// the bump texture that renderer slot 29 adds in stage 1 while bump mapping is on. `WORD` indices
// limit a draw to 65535 vertices; a larger group of tiles takes several draws.
#define TERRAIN_VERTEX_FORMAT (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX2)
#define MAX_DRAW_VERTICES 65535
#define MAX_DRAW_TILES (MAX_DRAW_VERTICES / TILE_VERTEX_COUNT)
#define MAX_TILES (TILE_GRID_SIDE * TILE_GRID_SIDE)

typedef void(THISCALL *WalkFunction)(void *terrain, void *corner_0, void *corner_1, void *corner_2,
                                     void *corner_3, int level, float size, void *model_node);
typedef void(THISCALL *TileDrawFunction)(void *terrain, void *corner_0, void *corner_1,
                                         void *corner_2, void *corner_3, const float *uv_0,
                                         const float *uv_1, const float *uv_2, const float *uv_3,
                                         int level, int detail_mode, int clip_flags);
typedef void(THISCALL *BindTextureFunction)(void *texture);

// Vertex in `TERRAIN_VERTEX_FORMAT`, in world coordinates. The specular color holds the fog.
typedef struct {
    float x;
    float height;
    float y;
    uint32_t diffuse;
    uint32_t specular;
    float u;
    float v;
    float bump_u;
    float bump_v;
} TerrainVertex;

// Visible tile recorded by `hook_tile_draw`. Corner `i` of the game's tile draw lies at column
// `corner_columns[i]` and row `corner_rows[i]` of the tile, 0 at its lowest cell x or y and 1 at
// the other side. `uvs_by_side[column][row]` holds the texture coordinates (u, v) of that corner,
// and `bump_uvs_by_side[column][row]` its bump texture coordinates.
typedef struct {
    int first_cell_x;
    int first_cell_y;
    int texture_index;
    int corner_columns[CORNER_COUNT];
    int corner_rows[CORNER_COUNT];
    float uvs_by_side[2][2][2];
    float bump_uvs_by_side[2][2][2];
} TileRecord;

// Bump texture coordinates at tile corners 0 to 3, per cell of tile side. The tile draw
// (0x43c4c0) gives each draw unit the coordinates (0, 0), (0, S), (S, S), (S, 0) at its corners
// 0 to 3, with S its side in cells, and the bump texture repeats once per cell
// (docs/game/drawing.md, "Corner records"). Times `TILE_SIDE_CELLS`, these values give each
// cell of the tile the same texels, as stage 1 wraps the coordinates past 1 (slot 29 leaves the
// address mode unchanged).
static const float BUMP_CORNER_UVS[CORNER_COUNT][2] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};

// Game values that the vertices of one frame need, read once per terrain draw.
typedef struct {
    const uint8_t *heightmap;
    const uint8_t *cloud_map;
    const uint8_t *added_light;
    const uint8_t *color_table;
    const uint32_t *fog_table;
    int cloud_offset;
    bool is_cloud_on;
    float cloudless_level;
    float fog_scale;
    float u_scale;
    float v_scale;
    float camera_matrix[MATRIX_SIDE * MATRIX_SIDE];
} FrameInputs;

// Mod config, whose `terrain_renderer` setting the walk hook reads at each terrain draw.
static const ModConfig *renderer_config;
static WalkFunction original_walk;
static TileDrawFunction original_tile_draw;
// Depth of the walk calls; the walk calls itself for each quadtree child.
static int walk_depth;
// Set while the walk of a frame records its tiles in `tiles` instead of the game drawing them.
static bool is_collecting;
static TileRecord tiles[MAX_TILES];
static int tile_count;
// Indices into `tiles`, grouped by texture by `sort_tiles_by_texture`.
static int tile_order[MAX_TILES];
// Vertices and indices of one draw, `TILE_VERTEX_COUNT` and `TILE_INDEX_COUNT` per tile.
static TerrainVertex draw_vertices[MAX_DRAW_TILES * TILE_VERTEX_COUNT];
static WORD draw_indices[MAX_DRAW_TILES * TILE_INDEX_COUNT];
static bool is_caps_logged;
static bool is_draw_error_logged;

// `IID_IDirect3DTnLHalDevice` of d3d.h: the device GUID of the hardware transform and lighting
// HAL device.
static const GUID TNL_HAL_DEVICE_GUID = {
    0xf5049e78, 0x4861, 0x11d2, {0xa4, 0x07, 0x00, 0xa0, 0xc9, 0x06, 0x29, 0xa8}};


// `is_renderer_usable` returns whether the renderer can draw the terrain of the current frame:
// the setting is on, the game objects exist, and the map and settings are ones it handles.
static bool is_renderer_usable(const void *terrain) {
    const void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    const void *renderer = read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    bool is_setting_on = renderer_config && renderer_config->is_terrain_renderer_on;
    if (!is_setting_on || !settings || !renderer)
        return false;

    // The renderer handles only the walks that start at level 9.
    if (!read_byte(terrain, TERRAIN_IS_LEVEL_9_WALK))
        return false;

    // The game's index shifts and masks must match the fixed values that the renderer uses.
    bool is_map_layout = read_int((const void *)MAP_SHIFT_ADDRESS, 0) == MAP_SHIFT &&
                         read_int((const void *)MAP_MASK_ADDRESS, 0) == MAP_MASK;
    bool is_grid_layout = read_int((const void *)GRID_SHIFT_ADDRESS, 0) == GRID_SHIFT &&
                          read_int((const void *)GRID_MASK_ADDRESS, 0) == GRID_MASK;
    return is_map_layout && is_grid_layout && read_pointer(renderer, RENDERER_DEVICE);
}


// `hook_tile_draw` records a visible tile in `tiles` instead of drawing it, while the walk of a
// frame collects the tiles.
static void THISCALL hook_tile_draw(void *terrain, void *corner_0, void *corner_1, void *corner_2,
                                    void *corner_3, const float *uv_0, const float *uv_1,
                                    const float *uv_2, const float *uv_3, int level,
                                    int detail_mode, int clip_flags) {
    // The tile draw calls itself at lower levels for the parts of a tile that it splits. Those
    // calls, and any tile past the capacity of `tiles`, go to the game's tile draw.
    if (!is_collecting || level != TILE_LEVEL || tile_count >= MAX_TILES) {
        original_tile_draw(terrain, corner_0, corner_1, corner_2, corner_3, uv_0, uv_1, uv_2, uv_3,
                           level, detail_mode, clip_flags);
        return;
    }

    // The first cell of the tile is the one with the lowest cell x and y among its corners.
    const void *corners[CORNER_COUNT] = {corner_0, corner_1, corner_2, corner_3};
    const float *uvs[CORNER_COUNT] = {uv_0, uv_1, uv_2, uv_3};
    int cell_xs[CORNER_COUNT];
    int cell_ys[CORNER_COUNT];
    int first_cell_x = INT_MAX;
    int first_cell_y = INT_MAX;
    for (int corner_index = 0; corner_index < CORNER_COUNT; corner_index++) {
        int cell_x = read_int(corners[corner_index], VERTEX_CELL_X);
        int cell_y = read_int(corners[corner_index], VERTEX_CELL_Y);
        cell_xs[corner_index] = cell_x;
        cell_ys[corner_index] = cell_y;
        first_cell_x = cell_x < first_cell_x ? cell_x : first_cell_x;
        first_cell_y = cell_y < first_cell_y ? cell_y : first_cell_y;
    }

    // The game splits each cell along the diagonal from corner 0 to corner 2, in the corner order
    // of the tile. `build_tile_indices` keeps that order; another order would change the terrain
    // shape, and a reversed winding would make the counterclockwise culling (renderer slot 49)
    // drop the triangles.
    TileRecord *tile = &tiles[tile_count];
    tile->first_cell_x = first_cell_x;
    tile->first_cell_y = first_cell_y;
    for (int corner_index = 0; corner_index < CORNER_COUNT; corner_index++) {
        int column = cell_xs[corner_index] > first_cell_x;
        int row = cell_ys[corner_index] > first_cell_y;
        tile->corner_columns[corner_index] = column;
        tile->corner_rows[corner_index] = row;
        tile->uvs_by_side[column][row][0] = uvs[corner_index][0];
        tile->uvs_by_side[column][row][1] = uvs[corner_index][1];
        const float *bump_uv = BUMP_CORNER_UVS[corner_index];
        tile->bump_uvs_by_side[column][row][0] = bump_uv[0] * TILE_SIDE_CELLS;
        tile->bump_uvs_by_side[column][row][1] = bump_uv[1] * TILE_SIDE_CELLS;
    }

    // The tile grid byte of the tile selects its texture by tile name index.
    const uint8_t *grid = read_pointer(terrain, TERRAIN_TILE_GRID);
    int grid_index = ((first_cell_y >> TILE_LEVEL) & GRID_MASK) << GRID_SHIFT;
    grid_index += (first_cell_x >> TILE_LEVEL) & GRID_MASK;
    tile->texture_index = grid[grid_index] & TILE_NAME_MASK;
    tile_count++;
}


// `read_frame_inputs` reads into `inputs` the game values that the vertices of the current
// terrain draw need.
static void read_frame_inputs(const void *terrain, FrameInputs *inputs) {
    const void *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    inputs->heightmap = read_pointer(terrain, TERRAIN_HEIGHTMAP);
    inputs->cloud_map = read_pointer(terrain, TERRAIN_CLOUD_MAP);
    inputs->added_light = get_field_address(terrain, TERRAIN_ADDED_LIGHT);
    inputs->color_table = read_pointer((const void *)COLOR_TABLE_POINTER_ADDRESS, 0);
    inputs->fog_table = (const uint32_t *)FOG_TABLE_ADDRESS;
    inputs->cloud_offset = read_int(terrain, TERRAIN_CLOUD_OFFSET);
    inputs->is_cloud_on = read_byte(settings, SETTINGS_IS_CLOUD_ON) && inputs->cloud_map;
    inputs->cloudless_level = read_float((const void *)CLOUDLESS_LEVEL_ADDRESS, 0);
    inputs->fog_scale = read_float((const void *)FOG_SCALE_ADDRESS, 0);
    inputs->u_scale = read_float((const void *)TEXTURE_U_SCALE_ADDRESS, 0);
    inputs->v_scale = read_float((const void *)TEXTURE_V_SCALE_ADDRESS, 0);
    memcpy(inputs->camera_matrix, (const void *)CAMERA_MATRIX_ADDRESS,
           sizeof inputs->camera_matrix);
}


// `find_cloud_level` returns the cloud level, from 0 to 1, at map cell (`cell_x`, `cell_y`), as
// the subdivision vertices (0x43b290) compute it.
static float find_cloud_level(const FrameInputs *inputs, int cell_x, int cell_y) {
    if (!inputs->is_cloud_on)
        return inputs->cloudless_level;
    int position = (cell_x << CLOUD_STEP_SHIFT) + inputs->cloud_offset;
    int column = (position >> CLOUD_STEP_SHIFT) & CLOUD_MAP_MASK;
    int next_column = (column + 1) & CLOUD_MAP_MASK;
    const uint8_t *row = &inputs->cloud_map[(cell_y & CLOUD_MAP_MASK) * CLOUD_MAP_SIDE];
    int level = row[column];
    level += ((row[next_column] - level) * (position & CLOUD_FRACTION_MASK)) >> CLOUD_STEP_SHIFT;
    return level / MAX_COLOR_LEVEL;
}


// `find_vertex_color` returns the opaque diffuse color of the vertex at map cell (`cell_x`,
// `cell_y`), whose heightmap entry is `cell`, from its lightmap, the cloud level, and the added
// light, converted through the game's color table.
static uint32_t find_vertex_color(const FrameInputs *inputs, const uint8_t *cell, int cell_x,
                                  int cell_y) {
    float cloud_level = find_cloud_level(inputs, cell_x, cell_y);
    int light_index = (cell_x & ADDED_LIGHT_MASK) * ADDED_LIGHT_SIDE + (cell_y & ADDED_LIGHT_MASK);
    const uint8_t *added_light = &inputs->added_light[light_index * MAP_CELL_BYTES];
    const uint8_t *lightmap = &cell[MAP_CELL_LIGHTMAP];
    uint32_t color = OPAQUE_ALPHA;
    for (int channel_index = 0; channel_index < COLOR_CHANNEL_COUNT; channel_index++) {
        float level = cloud_level * lightmap[channel_index] + added_light[channel_index];
        if (level > MAX_COLOR_LEVEL)
            level = MAX_COLOR_LEVEL;
        long table_index = lrintf(level);
        int shift = RED_CHANNEL_SHIFT - CHANNEL_BITS * channel_index;
        color |= (uint32_t)inputs->color_table[table_index] << shift;
    }
    return color;
}


// `find_fog_color` returns the fog color of the world point (`x`, `height`, `y`), as the tile
// draw computes it from the clip w of the point.
static uint32_t find_fog_color(const FrameInputs *inputs, float x, float height, float y) {
    // The camera matrix rows are 4 floats each; `w_column` starts at the column that gives w.
    const float *w_column = &inputs->camera_matrix[MATRIX_W_COLUMN];
    float w = x * w_column[0] + height * w_column[MATRIX_SIDE] + y * w_column[2 * MATRIX_SIDE] +
              w_column[3 * MATRIX_SIDE];
    long fog_index = lrintf(inputs->fog_scale * w);
    if (fog_index > FOG_TABLE_LAST_INDEX)
        fog_index = FOG_TABLE_LAST_INDEX;
    if (fog_index < 0)
        fog_index = 0;
    return inputs->fog_table[fog_index];
}


// `build_tile_vertices` writes the 5 x 5 vertices of `tile` to `vertices`, row by row from its
// first cell. The texture coordinates are interpolated bilinearly between the tile corners.
static void build_tile_vertices(const FrameInputs *inputs, const TileRecord *tile,
                                TerrainVertex *vertices) {
    for (int row = 0; row < TILE_SIDE_VERTICES; row++) {
        for (int column = 0; column < TILE_SIDE_VERTICES; column++) {
            // Map cell and texture coordinates of the vertex. Each tile corner weighs by the
            // shares of the tile between the vertex and the two sides opposite that corner.
            int cell_x = tile->first_cell_x + column;
            int cell_y = tile->first_cell_y + row;
            int cell_index = ((cell_y & MAP_MASK) << MAP_SHIFT) + (cell_x & MAP_MASK);
            const uint8_t *cell = &inputs->heightmap[cell_index * MAP_CELL_BYTES];
            float column_share = (float)column / TILE_SIDE_CELLS;
            float row_share = (float)row / TILE_SIDE_CELLS;
            float u = 0;
            float v = 0;
            float bump_u = 0;
            float bump_v = 0;
            for (int side_column = 0; side_column < 2; side_column++) {
                for (int side_row = 0; side_row < 2; side_row++) {
                    float column_weight = side_column ? column_share : 1 - column_share;
                    float row_weight = side_row ? row_share : 1 - row_share;
                    float weight = column_weight * row_weight;
                    const float *uv = tile->uvs_by_side[side_column][side_row];
                    const float *bump_uv = tile->bump_uvs_by_side[side_column][side_row];
                    u += weight * uv[0];
                    v += weight * uv[1];
                    bump_u += weight * bump_uv[0];
                    bump_v += weight * bump_uv[1];
                }
            }

            // The height byte is the height in meters, without the game's blend toward coarser
            // heights at distance.
            TerrainVertex *vertex = &vertices[row * TILE_SIDE_VERTICES + column];
            vertex->x = cell_x * MAP_CELL_METERS;
            vertex->height = cell[0];
            vertex->y = cell_y * MAP_CELL_METERS;
            vertex->diffuse = find_vertex_color(inputs, cell, cell_x, cell_y);
            vertex->specular = find_fog_color(inputs, vertex->x, vertex->height, vertex->y);
            vertex->u = u * inputs->u_scale;
            vertex->v = v * inputs->v_scale;
            vertex->bump_u = bump_u;
            vertex->bump_v = bump_v;
        }
    }
}


// `build_tile_indices` writes the triangle list of `tile` to `indices`: per cell, the triangles
// (corner 0, 1, 2) and (2, 3, 0) in the game's corner order. `first_vertex` is the position of
// the first tile vertex in the draw.
static void build_tile_indices(const TileRecord *tile, int first_vertex, WORD *indices) {
    static const int TRIANGLE_CORNERS[CELL_TRIANGLE_CORNERS] = {0, 1, 2, 2, 3, 0};
    int index_count = 0;
    for (int row = 0; row < TILE_SIDE_CELLS; row++) {
        for (int column = 0; column < TILE_SIDE_CELLS; column++) {
            for (int step = 0; step < CELL_TRIANGLE_CORNERS; step++) {
                int corner_index = TRIANGLE_CORNERS[step];
                int vertex_row = row + tile->corner_rows[corner_index];
                int vertex_column = column + tile->corner_columns[corner_index];
                int vertex_index = vertex_row * TILE_SIDE_VERTICES + vertex_column;
                indices[index_count++] = (WORD)(first_vertex + vertex_index);
            }
        }
    }
}


// `build_projection` writes to `projection` the camera matrix with new x and y columns. Direct3D
// then puts each world point at the screen pixel of the game's projection in `viewport`, with
// the game's z and w.
static void build_projection(const FrameInputs *inputs, const D3DVIEWPORT7 *viewport,
                             D3DMATRIX *projection) {
    float x_scale;
    float y_scale;
    find_screen_vertex_scale(&x_scale, &y_scale);
    float width = (float)viewport->dwWidth;
    float height = (float)viewport->dwHeight;
    float screen_x_scale = read_float((const void *)SCREEN_X_SCALE_ADDRESS, 0);
    float screen_x_offset = read_float((const void *)SCREEN_X_OFFSET_ADDRESS, 0);
    float screen_y_scale = read_float((const void *)SCREEN_Y_SCALE_ADDRESS, 0);
    float screen_y_offset = read_float((const void *)SCREEN_Y_OFFSET_ADDRESS, 0);

    // Direct3D maps x / w from -1 to 1 onto the viewport width, and y / w from 1 to -1 onto its
    // height, top to bottom. With these factors and shifts, x / w and y / w give the game's screen
    // position, converted to screen pixels by the interface scale factors (ui_scale.c).
    float x_factor = 2 * x_scale * screen_x_scale / width;
    float x_shift = 2 * (x_scale * screen_x_offset - viewport->dwX) / width - 1;
    float y_factor = -2 * y_scale * screen_y_scale / height;
    float y_shift = 1 - 2 * (y_scale * screen_y_offset - viewport->dwY) / height;

    // In each row, the new x entry is `x_factor` x + `x_shift` w, and the same for y; the z and
    // w entries stay the game's.
    float result[MATRIX_SIDE * MATRIX_SIDE];
    const float *matrix = inputs->camera_matrix;
    for (int row = 0; row < MATRIX_SIDE; row++) {
        const float *source = &matrix[row * MATRIX_SIDE];
        float *target = &result[row * MATRIX_SIDE];
        target[0] = source[0] * x_factor + source[MATRIX_W_COLUMN] * x_shift;
        target[1] = source[1] * y_factor + source[MATRIX_W_COLUMN] * y_shift;
        target[2] = source[2];
        target[3] = source[MATRIX_W_COLUMN];
    }
    memcpy(projection, result, sizeof result);
}


// `log_device_caps` logs once whether the device transforms vertices in hardware and whether it
// is the TnL HAL device, with the tile count of the first frame that the renderer draws.
static void log_device_caps(IDirect3DDevice7 *device) {
    if (is_caps_logged)
        return;
    is_caps_logged = true;
    D3DDEVICEDESC7 description;
    memset(&description, 0, sizeof description);
    if (FAILED(device->lpVtbl->GetCaps(device, &description))) {
        write_log("terrain renderer: device caps unknown");
        return;
    }
    bool is_hardware = (description.dwDevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0;
    bool is_tnl_device = !memcmp(&description.deviceGUID, &TNL_HAL_DEVICE_GUID, sizeof(GUID));
    write_log("terrain renderer: %s transform, %s device, %d tiles in the first frame",
              is_hardware ? "hardware" : "software", is_tnl_device ? "TnL HAL" : "other",
              tile_count);
}


// `sort_tiles_by_texture` fills `tile_order` with the indices of `tiles`, grouped by texture
// index with a counting sort. Group `i` starts at `group_starts[i]` and holds `group_counts[i]`
// tiles; both arrays hold `MAX_TILE_TEXTURES` entries.
static void sort_tiles_by_texture(int *group_starts, int *group_counts) {
    for (int texture_index = 0; texture_index < MAX_TILE_TEXTURES; texture_index++)
        group_counts[texture_index] = 0;
    for (int tile_index = 0; tile_index < tile_count; tile_index++)
        group_counts[tiles[tile_index].texture_index]++;

    // The groups follow each other in texture order, and each keeps the walk order of its tiles.
    int start = 0;
    for (int texture_index = 0; texture_index < MAX_TILE_TEXTURES; texture_index++) {
        group_starts[texture_index] = start;
        start += group_counts[texture_index];
    }
    int next_positions[MAX_TILE_TEXTURES];
    memcpy(next_positions, group_starts, sizeof next_positions);
    for (int tile_index = 0; tile_index < tile_count; tile_index++)
        tile_order[next_positions[tiles[tile_index].texture_index]++] = tile_index;
}


// `draw_tile_group` draws the `group_tile_count` tiles of one texture, with one draw per
// `MAX_DRAW_TILES` tiles. `group_tiles` lists their indices in `tiles`. Each draw builds its
// vertices in `draw_vertices`, in user memory, and the Direct3D runtime copies them.
static void draw_tile_group(IDirect3DDevice7 *device, const FrameInputs *inputs,
                            const int *group_tiles, int group_tile_count) {
    for (int first = 0; first < group_tile_count; first += MAX_DRAW_TILES) {
        int draw_tile_count = group_tile_count - first;
        if (draw_tile_count > MAX_DRAW_TILES)
            draw_tile_count = MAX_DRAW_TILES;
        for (int tile_index = 0; tile_index < draw_tile_count; tile_index++) {
            const TileRecord *tile = &tiles[group_tiles[first + tile_index]];
            int first_vertex = tile_index * TILE_VERTEX_COUNT;
            build_tile_vertices(inputs, tile, &draw_vertices[first_vertex]);
            build_tile_indices(tile, first_vertex, &draw_indices[tile_index * TILE_INDEX_COUNT]);
        }

        // Only the first failure is logged; a failing draw would otherwise add a line in every
        // frame.
        double profile_start = profile_now_debug();
        DWORD vertex_count = (DWORD)(draw_tile_count * TILE_VERTEX_COUNT);
        DWORD index_count = (DWORD)(draw_tile_count * TILE_INDEX_COUNT);
        HRESULT result = device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST,
                                                              TERRAIN_VERTEX_FORMAT, draw_vertices,
                                                              vertex_count, draw_indices,
                                                              index_count, 0);
        profile_add_debug(PROFILE_RENDERER_DRAW_CALLS, profile_start);
        if (FAILED(result) && !is_draw_error_logged) {
            write_log("terrain renderer: draw failed (0x%08lx)", (unsigned long)result);
            is_draw_error_logged = true;
        }
    }
}


// `draw_collected_tiles` draws the tiles collected during the walk, one texture at a time, and
// then restores the render states and viewport that it changes. The other terrain states come
// from renderer slot 29, which the game sets before the walk (TODO: confirm that the model walks
// keep them).
static void draw_collected_tiles(const void *terrain) {
    const void *renderer = read_pointer((const void *)RENDERER_POINTER_ADDRESS, 0);
    IDirect3DDevice7 *device = read_pointer(renderer, RENDERER_DEVICE);
    void *const *textures = read_pointer(terrain, TERRAIN_TILE_TEXTURES);
    log_device_caps(device);
    FrameInputs inputs;
    read_frame_inputs(terrain, &inputs);

    // The depth range from 0 to 0.98 gives the game's depth, 0.98 z / w.
    D3DVIEWPORT7 game_viewport;
    device->lpVtbl->GetViewport(device, &game_viewport);
    D3DVIEWPORT7 terrain_viewport = game_viewport;
    terrain_viewport.dvMinZ = 0;
    terrain_viewport.dvMaxZ = (float)*(const double *)DEPTH_SCALE_ADDRESS;
    DWORD lighting;
    DWORD fog_vertex_mode;
    DWORD clipping;
    device->lpVtbl->GetRenderState(device, D3DRENDERSTATE_LIGHTING, &lighting);
    device->lpVtbl->GetRenderState(device, D3DRENDERSTATE_FOGVERTEXMODE, &fog_vertex_mode);
    device->lpVtbl->GetRenderState(device, D3DRENDERSTATE_CLIPPING, &clipping);

    // With untransformed vertices, Direct3D lighting would replace the vertex colors, and a fog
    // vertex mode would replace the fog color of each vertex with a fog from the camera depth.
    // Without clipping, the triangles that cross the near plane would be drawn wrong. The
    // transforms stay set afterward; the game draws screen-space vertices, which skip them.
    D3DMATRIX identity;
    D3DMATRIX projection;
    float identity_values[MATRIX_SIDE * MATRIX_SIDE] = {1, 0, 0, 0, 0, 1, 0, 0,
                                                        0, 0, 1, 0, 0, 0, 0, 1};
    memcpy(&identity, identity_values, sizeof identity);
    build_projection(&inputs, &game_viewport, &projection);
    device->lpVtbl->SetViewport(device, &terrain_viewport);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_LIGHTING, FALSE);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_NONE);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_CLIPPING, TRUE);
    device->lpVtbl->SetTransform(device, D3DTRANSFORMSTATE_WORLD, &identity);
    device->lpVtbl->SetTransform(device, D3DTRANSFORMSTATE_VIEW, &identity);
    device->lpVtbl->SetTransform(device, D3DTRANSFORMSTATE_PROJECTION, &projection);

    // Each tile texture is bound with its game method, then drawn on all its tiles.
    int group_starts[MAX_TILE_TEXTURES];
    int group_counts[MAX_TILE_TEXTURES];
    sort_tiles_by_texture(group_starts, group_counts);
    for (int texture_index = 0; texture_index < MAX_TILE_TEXTURES; texture_index++) {
        void *texture = textures ? textures[texture_index] : NULL;
        if (group_counts[texture_index] == 0 || !texture)
            continue;
        void *const *texture_methods = read_pointer(texture, 0);
        BindTextureFunction bind_texture = texture_methods[TILE_TEXTURE_BIND_SLOT];
        bind_texture(texture);
        draw_tile_group(device, &inputs, &tile_order[group_starts[texture_index]],
                        group_counts[texture_index]);
    }

    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_LIGHTING, lighting);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_FOGVERTEXMODE, fog_vertex_mode);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_CLIPPING, clipping);
    device->lpVtbl->SetViewport(device, &game_viewport);

    // The interface scale hooks (ui_scale.c) put themselves back after each hooked call, but most
    // device calls above, such as `SetRenderState`, are not hooked. The Direct3D runtime can
    // replace the hooked methods during those calls; the game's next draws would then miss the
    // interface scale.
    keep_device_hooks();
}


// `hook_walk` runs the game's walk. Around the outermost call of a frame, while the renderer is
// usable, it makes the tile draw hook collect the visible tiles, and then draws them.
static void THISCALL hook_walk(void *terrain, void *corner_0, void *corner_1, void *corner_2,
                               void *corner_3, int level, float size, void *model_node) {
    bool is_root = walk_depth == 0;
    if (is_root) {
        tile_count = 0;
        is_collecting = is_renderer_usable(terrain);
    }
    walk_depth++;
    original_walk(terrain, corner_0, corner_1, corner_2, corner_3, level, size, model_node);
    walk_depth--;

    // The tiles are drawn after the whole walk; the nested calls only collect.
    if (!is_root || !is_collecting)
        return;
    is_collecting = false;
    double profile_start = profile_now_debug();
    draw_collected_tiles(terrain);
    profile_add_debug(PROFILE_TERRAIN_RENDERER, profile_start);
}


// `install_terrain_renderer` hooks the tile draw and the walk, also while `terrain_renderer` is
// off. A change in the options then needs no game restart. Without the tile draw hook, the walk
// stays unhooked.
void install_terrain_renderer(InstallHookFunction install_hook, const ModConfig *config) {
    renderer_config = config;
    original_tile_draw = install_hook(TILE_DRAW_ADDRESS, TILE_DRAW_STOLEN_BYTES,
                                      (const void *)hook_tile_draw);
    if (!original_tile_draw) {
        write_log("hook of the terrain tile draw failed: game terrain draw");
        return;
    }
    original_walk = install_hook(WALK_ADDRESS, WALK_STOLEN_BYTES, (const void *)hook_walk);
    if (!original_walk)
        write_log("hook of the terrain walk failed: game terrain draw");
}
