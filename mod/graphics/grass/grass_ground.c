// Grass ground: this file finds the ground data that the grass pass (grass.c) reads at each
// tuft. After a map load, `grass_prepare_ground_samples` averages each tile texture over a grid
// of blocks, and `grass_find_lit_ground_density` turns a block color, tinted by the light at the
// tuft, into a grass density. Grass grows only where the ground looks grassy: sand, snow, ice,
// gray rock and roads stay bare. The other functions find the ground height, the slope and the
// light at a map position, and whether the terrain grid of the path search blocks it. The light
// follows the terrain draw: the lightmap, darkened by the scrolling cloud shadows, plus the
// added light. The tree draw (trees.c) also reads the mission light.
//
// The gc.exe addresses and the shared object offsets are in the gc_*.h headers (mod/game/). The
// hexadecimal numbers below are byte offsets in game objects that only this file reads. The
// formats are in docs/game/drawing.md, section "Terrain".

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mod.h"
#include "fast_math.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_path_search.h"
#include "gc_sessions.h"
#include "grass_ground.h"
#include "fog_of_war.h"

// The settings block holds the cloud switch and the terrain object. While the switch is clear,
// the terrain draw uses the cloudless level instead of the cloud map. The cloud map (rows of
// 128 levels) and the added light table both hold 128x128 entries, and they repeat every 128 map
// cells along each map side. The array of tile names holds one game string per tile of the
// mission map.
#define TERRAIN_CLOUD_SPEED 0x2c        // float, from the mission ENV file
#define ADDED_LIGHT_BYTES 4             // red, green, blue, unused
#define LIGHT_TABLE_SIDE 128            // entries along each side of both tables
#define LIGHT_TABLE_INDEX_MASK 0x7f
#define TERRAIN_TILE_COUNT 0
#define SETTINGS_IS_BUMP_ON 0x7dd        // byte, bump mapping option
#define TERRAIN_BUMP_TEXTURE 0x14        // pointer, null when the map has no bump texture
// The bump texture of a map lies next to its .SLP file and is named `<map>BUMPMAP.TGA`.
#define BUMP_TEXTURE_SUFFIX "BUMPMAP.TGA"

// The image loaders return an object from the game's `operator new`, with the pixels top row
// first, in red, green, blue (and alpha) order. The object must go back to the game's
// `operator delete`; the mod's `free` would use the heap of another C runtime.
#define RGB_PIXEL_BYTES 3
#define RGBA_PIXEL_BYTES 4
#define MAX_COLOR_LEVEL 255.0f        // highest color level

// A map cell is 4 bytes: the height, then the red, green and blue lightmap bytes. A tile covers
// 4x4 cells. Bits 0 to 5 of a tile grid byte select the tile, and bits 6 and 7 turn its texture.
#define CELL_RED 1
#define CELL_GREEN 2
#define CELL_BLUE 3
#define TILE_METERS 50.0f
#define TILE_GRID_SIDE 128        // tiles along each map side
#define TILE_INDEX_MASK 0x3f
#define TILE_TURN_SHIFT 6
#define MAX_TILES 64                // tile indexes have 6 bits
#define TILE_SIDE_SAMPLES 32        // blocks along each side of a tile texture
#define TILE_PATH_SIZE 300

// Tile names read `<set>_<material><number>`. The `Roa` tiles draw the roads: `<set>_Roa1` is
// full road, `<set>_Roa2` the plain ground of the set, and 3 to 5 blend the two
// (docs/game/drawing.md, "Terrain"). Every tile set with `Roa` tiles has both textures in
// graphics.sdf, and the jungle sets have no `Roa` tiles. The color position of a block is 0 at
// the plain ground color and 1 at the road color. Over the 9 tile sets with `Roa` tiles, 95% of
// the plain ground blocks sit below 0.01 to 0.22 (by set), and 95% of the road blocks above
// 0.61 to 0.96.
#define ROAD_MATERIAL "roa"        // compared in any letter case
#define ROAD_MATERIAL_LENGTH 3
#define ROAD_TEXTURE_NUMBER '1'
#define PLAIN_TEXTURE_NUMBER '2'
#define ROAD_START_POSITION 0.3f               // color position where the road share starts rising
#define ROAD_END_POSITION 0.7f                 // color position of full road share
#define MIN_ROAD_CONTRAST_SQUARED 1e-6f        // squared color distance from plain ground to road
#define COLOR_CHANNELS 3                       // red, green, blue

// The terrain grid of the path search (docs/game/path_search.md) holds 1024x1024 cells of 2 bits,
// row by row, and the cell with the lowest x of each byte sits in its two highest bits. Its
// .SLP file marks the ground under the buildings of a mission with value 3. That value blocks
// every ground unit. Inside the playfield, the other blocking cells are cliffs: on W_MISSION8, the
// blocking cells near buildings have a median slope of 0.01 and the others 1.54, where the slope
// fade leaves no grass anyway. Outside the playfield, every cell blocks.
#define TERRAIN_GRID_SIDE 1024        // cells along each map side
#define TERRAIN_GRID_ROW_BYTES 256
#define TERRAIN_GRID_CELL_METERS 6.25f
#define TERRAIN_GRID_CELLS_PER_BYTE 4
#define TERRAIN_GRID_CELL_BITS 2
#define TERRAIN_GRID_CELL_MASK 3
#define BLOCKING_CELL_VALUE 3        // cliffs and buildings
// On W_MISSION8, the open grid ground is one cell narrower than the .ENV playfield along x and
// along y, and all 604 cells of the playfield edge rows on two sides block, with no buildings or
// cliffs there. Counted as blocked, they would leave a bare line along the map edges. The margin
// leaves out one grid cell along each of the four playfield sides.
#define PLAYFIELD_EDGE_MARGIN TERRAIN_GRID_CELL_METERS
// The playfield square comes from the mission's .ENV file. `CL_Session::SetupWorld` (0x4a1640)
// loads it with 0x4b8ed0 into the environment object inside `CL_Session` (docs/game/drawing.md).
#define SESSION_ENVIRONMENT 0x6c               // environment object, inside the session
#define ENVIRONMENT_PLAYFIELD_X 0x40           // float, playfield origin x
#define ENVIRONMENT_PLAYFIELD_Y 0x44           // float, playfield origin y
#define ENVIRONMENT_PLAYFIELD_SIDE 0x48        // float, playfield side length
// The .ENV ambient and sun colors, 3 floats each from 0 to 1 (docs/game/drawing.md, "Sky").
#define ENVIRONMENT_AMBIENT 0x0        // red, green, blue
#define ENVIRONMENT_SUN 0xc
// The .ENV sun direction vector, 3 floats (same section). TODO: confirm the axis order, and
// whether the vector points toward the sun or away from it.
#define ENVIRONMENT_SUN_DIRECTION 0x18
#define SUN_DIRECTION_AXES 3
#define FLOAT_BYTES 4

// Ground color limits of `find_ground_density`, for colors from 0 to 1. Each pair bounds a smooth
// transition from no grass to full grass (or the reverse). The tile textures have mean hues of
// about 30 degrees for sand and 45 to 60 degrees for grassy ground.
#define GRAY_SATURATION 0.12f
#define GRASS_SATURATION 0.3f
#define DARK_VALUE 0.1f
#define LIT_VALUE 0.25f
#define BRIGHT_VALUE 0.8f
#define WHITE_VALUE 0.92f
#define SAND_HUE_DEGREES 34.0f
#define GRASS_HUE_DEGREES 44.0f
#define HUE_SECTOR_DEGREES 60.0f        // hue span between a primary and a secondary color

typedef struct {
    int width;
    int height;
    uint8_t *pixels;
} GameImage;

typedef GameImage *(*LoadImageFunction)(const char *path);
typedef void(THISCALL *FreeImagePixelsFunction)(GameImage *image);
typedef void (*GameDeleteFunction)(void *object);

// Each tile index has a block grid of the tile texture, row by row, with row 0 at the top of the
// image. `sampled_terrain` is the terrain object that the samples belong to. `road_set_samples`
// holds the block grid of a road or plain ground texture while `find_set_texture_color` averages
// it.
static GroundSample tile_samples[MAX_TILES][TILE_SIDE_SAMPLES * TILE_SIDE_SAMPLES];
static bool is_tile_sampled[MAX_TILES];
static const void *sampled_terrain;
static bool is_sampling_pending = true;
static GroundSample road_set_samples[TILE_SIDE_SAMPLES * TILE_SIDE_SAMPLES];
// `bump_texture_path` names the bump texture of the loaded map, empty before the first map load.
// `bump_texture_level` holds its mean level, or 1, a neutral factor, when it could not be read.
static char bump_texture_path[TILE_PATH_SIZE];
static float bump_texture_level = 1;
// `terrain_grid_copy` holds the terrain grid as it was at the first scene draw after a map load,
// and `is_grid_copy_pending` marks it as old until then. The dropship call blocks the ground
// under a called ship in the live grid (`maps_block_map_disc`, mod/pathfinding/maps.c); with the
// live grid, the grass under a called ship would vanish.
static uint8_t terrain_grid_copy[TERRAIN_GRID_SIDE * TERRAIN_GRID_ROW_BYTES];
static bool is_grid_copy_pending = true;
// `ground_version` grows each time `sample_ground_tiles` or `grass_prepare_terrain_grid_copy`
// replaces the tile samples or the grid copy. The grass block cache (grass_cache.c) holds values
// computed from both and drops them when the version changes.
static unsigned ground_version;


// `clamp_index` limits `index` to the valid indexes of an array of `count` elements.
static int clamp_index(int index, int count) {
    if (index < 0)
        return 0;
    return index >= count ? count - 1 : index;
}


// `find_hue_degrees` returns the HSV hue of a color, from -60 to 300 degrees, given its
// brightest and darkest channels. Gray colors get hue 0.
static float find_hue_degrees(float red, float green, float blue, float brightest, float darkest) {
    float range = brightest - darkest;
    if (range <= 0)
        return 0;
    if (brightest == red)
        return HUE_SECTOR_DEGREES * (green - blue) / range;
    if (brightest == green)
        return HUE_SECTOR_DEGREES * (2 + (blue - red) / range);
    return HUE_SECTOR_DEGREES * (4 + (red - green) / range);
}


// `find_ground_density` returns the grass density, from 0 to 1, on ground of the given color.
// Each color property (saturation, brightness, hue) gives a share from 0 to 1, and the density
// is their product: grass grows fully only on colored, lit, yellow to green ground.
static float find_ground_density(float red, float green, float blue) {
    float brightest = fmaxf(red, fmaxf(green, blue));
    float darkest = fminf(red, fminf(green, blue));
    // Snow and ice textures are blue-white; grass on them would look wrong.
    bool is_blue = blue > red && blue >= green;
    if (brightest <= 0 || is_blue)
        return 0;

    // Gray rock and dark ground get no grass.
    float saturation = (brightest - darkest) / brightest;
    float saturation_share = grass_smooth_step(GRAY_SATURATION, GRASS_SATURATION, saturation);
    float light_share = grass_smooth_step(DARK_VALUE, LIT_VALUE, brightest);

    // Sand textures are orange and bright, while the grassy textures are yellow to green and
    // darker. Without the hue and brightness limits, grass would grow on sand.
    float hue = find_hue_degrees(red, green, blue, brightest, darkest);
    float hue_share = grass_smooth_step(SAND_HUE_DEGREES, GRASS_HUE_DEGREES, hue);
    float bright_share = 1 - grass_smooth_step(BRIGHT_VALUE, WHITE_VALUE, brightest);
    return saturation_share * light_share * hue_share * bright_share;
}


// `grass_find_lit_ground_density` tints the color of `sample` by `light` divided by its brightest
// channel, and returns the `find_ground_density` of the tinted color. The road share of `sample`
// lowers the density, down to 0 on full road.
float grass_find_lit_ground_density(const GroundSample *sample, const float light[3]) {
    // The lightmap tints the drawn ground. Under the green light (39, 49, 45) of W_MISSION8, its
    // tan DBA_MOU2 tiles look olive and grassy, while desert sand under the warm light
    // (175, 134, 98) of MISSION1 stays orange. The light brightness is left out (TODO: confirm
    // why).
    float brightest_light = fmaxf(light[0], fmaxf(light[1], light[2]));
    if (brightest_light <= 0)
        return 0;
    float red = sample->red * light[0] / brightest_light;
    float green = sample->green * light[1] / brightest_light;
    float blue = sample->blue * light[2] / brightest_light;
    return find_ground_density(red, green, blue) * (1 - sample->road_share);
}


// `sample_tile_block` stores in `sample` the mean color of one block of a tile texture. The
// texture is split into `TILE_SIDE_SAMPLES` blocks along each side; `block_x` and `block_y`
// count the blocks from the top left image corner. The block gets no road share;
// `mark_road_blocks` sets it on road tiles.
static void sample_tile_block(const GameImage *image, int pixel_bytes, int block_x, int block_y,
                              GroundSample *sample) {
    int first_x = block_x * image->width / TILE_SIDE_SAMPLES;
    int end_x = (block_x + 1) * image->width / TILE_SIDE_SAMPLES;
    int first_y = block_y * image->height / TILE_SIDE_SAMPLES;
    int end_y = (block_y + 1) * image->height / TILE_SIDE_SAMPLES;
    // In an image smaller than `TILE_SIDE_SAMPLES` pixels along a side, some blocks would hold
    // no pixel; they take one pixel instead.
    if (end_x <= first_x)
        end_x = first_x + 1;
    if (end_y <= first_y)
        end_y = first_y + 1;

    // Pixels are stored row by row, `pixel_bytes` bytes each.
    float red_sum = 0;
    float green_sum = 0;
    float blue_sum = 0;
    int pixel_count = 0;
    for (int pixel_y = first_y; pixel_y < end_y && pixel_y < image->height; pixel_y++) {
        for (int pixel_x = first_x; pixel_x < end_x && pixel_x < image->width; pixel_x++) {
            int pixel_index = pixel_y * image->width + pixel_x;
            const uint8_t *pixel = &image->pixels[pixel_index * pixel_bytes];
            red_sum += (float)pixel[0];
            green_sum += (float)pixel[1];
            blue_sum += (float)pixel[2];
            pixel_count++;
        }
    }

    // The scale turns the color sums into mean colors from 0 to 1.
    float scale = pixel_count ? 1.0f / (MAX_COLOR_LEVEL * (float)pixel_count) : 0;
    sample->red = red_sum * scale;
    sample->green = green_sum * scale;
    sample->blue = blue_sum * scale;
    sample->road_share = 0;
}


// `load_image` loads the TGA image at `path` with the game's image loaders, and sets
// `pixel_bytes` to its bytes per pixel. It returns NULL when neither loader reads the file.
static GameImage *load_image(const char *path, int *pixel_bytes) {
    // The tile textures are 24-bit, and textures with alpha are 32-bit. TODO: confirm that the
    // 24-bit loader returns NULL for a 32-bit file.
    *pixel_bytes = RGB_PIXEL_BYTES;
    GameImage *image = ((LoadImageFunction)LOAD_RGB_IMAGE_ADDRESS)(path);
    if (image)
        return image;
    *pixel_bytes = RGBA_PIXEL_BYTES;
    return ((LoadImageFunction)LOAD_RGBA_IMAGE_ADDRESS)(path);
}


// `free_image` frees the pixels and then the object of an image from `load_image`.
static void free_image(GameImage *image) {
    ((FreeImagePixelsFunction)FREE_IMAGE_PIXELS_ADDRESS)(image);
    ((GameDeleteFunction)GAME_DELETE_ADDRESS)(image);
}


// `load_usable_image` loads the image at `path` like `load_image`, but returns NULL and logs the
// path when the image is missing or has no pixels.
static GameImage *load_usable_image(const char *path, int *pixel_bytes) {
    GameImage *image = load_image(path, pixel_bytes);
    bool is_image_usable = image && image->pixels && image->width > 0 && image->height > 0;
    if (is_image_usable)
        return image;
    mod_write_log("grass: cannot read %s", path);
    if (image)
        free_image(image);
    return NULL;
}


// `sample_texture` fills `samples` with the block grid of the texture
// `textures/<texture_name>.tga`. It returns false when the texture cannot be read.
static bool sample_texture(const char *texture_name, GroundSample *samples) {
    char path[TILE_PATH_SIZE];
    snprintf(path, sizeof path, "textures/%s.tga", texture_name);
    int pixel_bytes;
    GameImage *image = load_usable_image(path, &pixel_bytes);
    if (!image)
        return false;

    for (int block_y = 0; block_y < TILE_SIDE_SAMPLES; block_y++) {
        for (int block_x = 0; block_x < TILE_SIDE_SAMPLES; block_x++) {
            int sample_index = block_y * TILE_SIDE_SAMPLES + block_x;
            sample_tile_block(image, pixel_bytes, block_x, block_y, &samples[sample_index]);
        }
    }
    free_image(image);
    return true;
}


// `is_road_tile` tells whether `tile_name` names a road tile. In a road tile name, the material
// after the first underscore starts with `Roa`.
static bool is_road_tile(const char *tile_name) {
    const char *material = strchr(tile_name, '_');
    return material && !_strnicmp(&material[1], ROAD_MATERIAL, ROAD_MATERIAL_LENGTH);
}


// `find_set_texture_color` stores in `color` the mean color of one texture of the tile set. The
// texture name is `tile_name` with `texture_number` as its last character, such as `<set>_Roa1`
// for a road tile of the set. It returns false when the texture cannot be read.
static bool find_set_texture_color(const char *tile_name, char texture_number,
                                   float color[COLOR_CHANNELS]) {
    // Road tile names end in one digit, from 1 to 5, and are never empty after `is_road_tile`.
    char texture_name[TILE_PATH_SIZE];
    snprintf(texture_name, sizeof texture_name, "%s", tile_name);
    size_t name_length = strlen(texture_name);
    texture_name[name_length - 1] = texture_number;
    if (!sample_texture(texture_name, road_set_samples))
        return false;

    // The texture color is the mean of its block colors.
    int sample_count = TILE_SIDE_SAMPLES * TILE_SIDE_SAMPLES;
    float sums[COLOR_CHANNELS] = {0, 0, 0};
    for (int sample_index = 0; sample_index < sample_count; sample_index++) {
        const GroundSample *sample = &road_set_samples[sample_index];
        sums[0] += sample->red;
        sums[1] += sample->green;
        sums[2] += sample->blue;
    }
    for (int channel = 0; channel < COLOR_CHANNELS; channel++)
        color[channel] = sums[channel] / (float)sample_count;
    return true;
}


// `mark_road_blocks` sets the road share of each block in `samples` when `tile_name` is a road
// tile; `samples` holds the block grid of `tile_name`. The share follows the color position of
// the block on the line from the plain ground color of the tile set to its road color.
static void mark_road_blocks(const char *tile_name, GroundSample *samples) {
    float road_color[COLOR_CHANNELS];
    float plain_color[COLOR_CHANNELS];
    if (!is_road_tile(tile_name))
        return;
    bool is_road_color_found = find_set_texture_color(tile_name, ROAD_TEXTURE_NUMBER, road_color);
    if (!is_road_color_found ||
        !find_set_texture_color(tile_name, PLAIN_TEXTURE_NUMBER, plain_color))
        return;

    // The road axis runs from the plain ground color to the road color. With almost equal colors,
    // the positions below would divide by almost 0.
    float road_axis[COLOR_CHANNELS];
    float axis_length_squared = 0;
    for (int channel = 0; channel < COLOR_CHANNELS; channel++) {
        road_axis[channel] = road_color[channel] - plain_color[channel];
        axis_length_squared += road_axis[channel] * road_axis[channel];
    }
    if (axis_length_squared < MIN_ROAD_CONTRAST_SQUARED)
        return;

    // The color position of a block is its projection on the road axis, as a share of the axis
    // length.
    int sample_count = TILE_SIDE_SAMPLES * TILE_SIDE_SAMPLES;
    for (int sample_index = 0; sample_index < sample_count; sample_index++) {
        GroundSample *sample = &samples[sample_index];
        float color[COLOR_CHANNELS] = {sample->red, sample->green, sample->blue};
        float projection = 0;
        for (int channel = 0; channel < COLOR_CHANNELS; channel++)
            projection += (color[channel] - plain_color[channel]) * road_axis[channel];
        float position = projection / axis_length_squared;
        sample->road_share = grass_smooth_step(ROAD_START_POSITION, ROAD_END_POSITION, position);
    }
}


// `find_bump_texture_level` returns the mean level of the map bump texture, from 0 to 1, or 1
// when it cannot be read. With bump mapping on, the terrain draw multiplies the ground by this
// texture, and the grass tint (grass_tuft.c) is multiplied by its mean level to match.
static float find_bump_texture_level(void) {
    if (!bump_texture_path[0])
        return 1;
    int pixel_bytes;
    GameImage *image = load_usable_image(bump_texture_path, &pixel_bytes);
    if (!image)
        return 1;

    // The mean covers the red, green and blue levels of every pixel, without alpha.
    double level_sum = 0;
    int pixel_count = image->width * image->height;
    for (int pixel_index = 0; pixel_index < pixel_count; pixel_index++) {
        const uint8_t *pixel = &image->pixels[pixel_index * pixel_bytes];
        level_sum += pixel[0] + pixel[1] + pixel[2];
    }
    free_image(image);
    float level = (float)(level_sum / (COLOR_CHANNELS * MAX_COLOR_LEVEL * (float)pixel_count));
    mod_write_log("grass: bump texture level %.3f (%s)", level, bump_texture_path);
    return level;
}


// `sample_ground_tiles` samples the tile textures that the tile name array (`[0x82f4a8]`) names
// for the mission map, and logs how many tiles it could read and the playfield square. Tiles
// past `MAX_TILES` stay unsampled.
static void sample_ground_tiles(const GroundTables *ground) {
    memset(is_tile_sampled, 0, sizeof is_tile_sampled);
    const GameString *names = gc_read_pointer((const void *)TILE_NAMES_POINTER_ADDRESS, 0);
    int tile_count = ground->tile_count < MAX_TILES ? ground->tile_count : MAX_TILES;
    int sampled_count = 0;
    for (int tile_index = 0; names && tile_index < tile_count; tile_index++) {
        const char *name = names[tile_index].text;
        is_tile_sampled[tile_index] = name && sample_texture(name, tile_samples[tile_index]);
        if (is_tile_sampled[tile_index])
            mark_road_blocks(name, tile_samples[tile_index]);
        sampled_count += is_tile_sampled[tile_index];
    }
    mod_write_log(
        "grass: sampled %d of %d ground textures; playfield from (%.0f, %.0f), side %.0f m",
        sampled_count, ground->tile_count, ground->playfield_min_x, ground->playfield_min_y,
        ground->playfield_side);
    bump_texture_level = find_bump_texture_level();
    sampled_terrain = ground->terrain;
    is_sampling_pending = false;
    ground_version++;
}


// `grass_prepare_ground_samples` samples the tile textures again after a map load, or when the
// terrain object differs from the sampled one.
void grass_prepare_ground_samples(const GroundTables *ground) {
    // The terrain object of a new map could sit at the address of the old one; the pending flag
    // set by `grass_note_ground_map_loaded` still marks the samples as old then.
    bool is_new_map = is_sampling_pending || ground->terrain != sampled_terrain;
    if (is_new_map)
        sample_ground_tiles(ground);
}


// `grass_note_ground_map_loaded` makes the next `grass_prepare_ground_samples` call sample the
// tile textures and the bump texture, and the next `grass_prepare_terrain_grid_copy` call copy the
// terrain grid. The bump texture path is `map_name` with `BUMP_TEXTURE_SUFFIX` in place of its
// extension.
void grass_note_ground_map_loaded(const char *map_name) {
    is_sampling_pending = true;
    is_grid_copy_pending = true;
    snprintf(bump_texture_path, sizeof bump_texture_path, "%s", map_name);
    char *extension = strrchr(bump_texture_path, '.');
    if (extension)
        *extension = '\0';
    size_t length = strlen(bump_texture_path);
    snprintf(&bump_texture_path[length], sizeof bump_texture_path - length, "%s",
             BUMP_TEXTURE_SUFFIX);
}


// `grass_read_bump_texture_level` returns `bump_texture_level`.
float grass_read_bump_texture_level(void) {
    return bump_texture_level;
}


// `grass_prepare_terrain_grid_copy` copies the live terrain grid to `terrain_grid_copy` when
// `is_grid_copy_pending` marks the copy as old.
void grass_prepare_terrain_grid_copy(void) {
    if (!is_grid_copy_pending)
        return;
    memcpy(terrain_grid_copy, (const void *)TERRAIN_GRID_ADDRESS, sizeof terrain_grid_copy);
    is_grid_copy_pending = false;
    ground_version++;
}


// `find_tile_coordinates` converts a position inside a tile (`x_fraction` and `y_fraction`, from
// 0 to 1 toward larger map x and y) to the texture coordinates `u` and `v` of the drawn tile
// texture, for the given texture turn. `v` = 0 is the top image row.
static void find_tile_coordinates(float x_fraction, float y_fraction, int turn, float *u,
                                  float *v) {
    // Each case matches the texture coordinates that the terrain draw (0x43c3ad) gives the tile
    // corners for that turn, from its table (0x6ad5f0).
    switch (turn) {
    case 0:
        *u = x_fraction;
        *v = 1 - y_fraction;
        break;
    case 1:
        *u = 1 - y_fraction;
        *v = 1 - x_fraction;
        break;
    case 2:
        *u = 1 - x_fraction;
        *v = y_fraction;
        break;
    default:
        *u = y_fraction;
        *v = x_fraction;
        break;
    }
}


// `grass_find_ground_sample` returns the tile texture block under the map position (`x`, `y`), in
// meters. It returns NULL outside the map and on tiles with an unsampled texture.
const GroundSample *grass_find_ground_sample(const GroundTables *ground, float x, float y) {
    float tile_x_position = x / TILE_METERS;
    float tile_y_position = y / TILE_METERS;
    int tile_x = (int)floorf(tile_x_position);
    int tile_y = (int)floorf(tile_y_position);
    bool is_x_inside = tile_x >= 0 && tile_x < TILE_GRID_SIDE;
    if (!is_x_inside || tile_y < 0 || tile_y >= TILE_GRID_SIDE)
        return NULL;

    // The tile grid holds one byte per tile, row by row, like the map cells.
    uint8_t tile_byte = ground->tile_grid[tile_y * TILE_GRID_SIDE + tile_x];
    int tile_index = tile_byte & TILE_INDEX_MASK;
    bool is_known_tile = tile_index < ground->tile_count && tile_index < MAX_TILES;
    if (!is_known_tile || !is_tile_sampled[tile_index])
        return NULL;

    // Find the texture block under the position, as the drawn texture turns with the tile.
    float u;
    float v;
    find_tile_coordinates(tile_x_position - (float)tile_x, tile_y_position - (float)tile_y,
                          tile_byte >> TILE_TURN_SHIFT, &u, &v);
    int sample_x = clamp_index((int)(u * TILE_SIDE_SAMPLES), TILE_SIDE_SAMPLES);
    int sample_y = clamp_index((int)(v * TILE_SIDE_SAMPLES), TILE_SIDE_SAMPLES);
    return &tile_samples[tile_index][sample_y * TILE_SIDE_SAMPLES + sample_x];
}


// `get_map_cell` returns the heightmap cell (`cell_x`, `cell_y`), with each coordinate clamped
// to the map. Cells are stored row by row, with row 0 at the south map edge.
static const uint8_t *get_map_cell(const GroundTables *ground, int cell_x, int cell_y) {
    int x = clamp_index(cell_x, MAP_SIDE_CELLS);
    int y = clamp_index(cell_y, MAP_SIDE_CELLS);
    return &ground->heightmap[(y * MAP_SIDE_CELLS + x) * MAP_CELL_BYTES];
}


// `grass_find_cloud_level` returns the cloud level, from 0 to 1, that the terrain draw multiplies
// with the lightmap bytes of the map cell (`cell_x`, `cell_y`).
float grass_find_cloud_level(const GroundTables *ground, int cell_x, int cell_y) {
    if (!ground->is_cloud_on)
        return ground->cloudless_level;
    // As in the terrain vertex color (0x43b290), the cloud map scrolls along map x by the cloud
    // offset, and the level is interpolated linearly between two cloud map columns.
    uint32_t position = (uint32_t)cell_x * CLOUD_STEPS_PER_CELL + (uint32_t)ground->cloud_offset;
    uint32_t cloud_x = position >> CLOUD_STEP_SHIFT;
    int fraction = (int)(position & CLOUD_FRACTION_MASK);
    uint32_t row_index = (uint32_t)cell_y & LIGHT_TABLE_INDEX_MASK;
    const uint8_t *row = &ground->cloud_map[row_index * LIGHT_TABLE_SIDE];
    int first_level = row[cloud_x & LIGHT_TABLE_INDEX_MASK];
    int second_level = row[(cloud_x + 1) & LIGHT_TABLE_INDEX_MASK];
    // The game shifts the level change right, which rounds it down. A plain division would round
    // a negative change toward zero instead.
    int level_change = floor_divide((second_level - first_level) * fraction, CLOUD_STEPS_PER_CELL);
    int level = first_level + level_change;
    return (float)level / MAX_COLOR_LEVEL;
}


// `add_cell_light` adds to `light` the red, green and blue light of the map cell (`cell_x`,
// `cell_y`), from 0 to 1, times `weight`. The added light counts `added_light_share` times, and
// the cloud level counts only when `is_cloud_used` is set.
static void add_cell_light(const GroundTables *ground, int cell_x, int cell_y, float weight,
                           float added_light_share, bool is_cloud_used, float light[3]) {
    // The terrain draw lights its subdivision vertices (0x43b290) with the cloud level times the
    // lightmap byte, plus the byte from the added light table, capped at 255. Unlike the cloud
    // map, the added light table holds the entries of one map x in a row.
    const uint8_t *cell = get_map_cell(ground, cell_x, cell_y);
    float cloud_level = is_cloud_used ? grass_find_cloud_level(ground, cell_x, cell_y) : 1;
    uint32_t table_column = (uint32_t)cell_y & LIGHT_TABLE_INDEX_MASK;
    uint32_t table_row = (uint32_t)cell_x & LIGHT_TABLE_INDEX_MASK;
    uint32_t added_index = table_row * LIGHT_TABLE_SIDE + table_column;
    const uint8_t *added_light = &ground->added_light[added_index * ADDED_LIGHT_BYTES];
    for (int channel = 0; channel < 3; channel++) {
        float added_level = added_light_share * (float)added_light[channel];
        float level = cloud_level * (float)cell[CELL_RED + channel] + added_level;
        light[channel] += weight * fminf(level, MAX_COLOR_LEVEL) / MAX_COLOR_LEVEL;
    }
}


// `interpolate_ground_light` stores in `light` the red, green and blue light at the map position
// (`x`, `y`), with the share `added_light_share` of the added light, and with or without the
// cloud level. It interpolates bilinearly between the four nearest cells. The terrain draw places
// the cells as vertices at whole multiples of `MAP_CELL_METERS`.
static void interpolate_ground_light(const GroundTables *ground, float x, float y,
                                     float added_light_share, bool is_cloud_used, float light[3]) {
    float cell_x_position = x / MAP_CELL_METERS;
    float cell_y_position = y / MAP_CELL_METERS;
    int cell_x = (int)floorf(cell_x_position);
    int cell_y = (int)floorf(cell_y_position);
    float x_weight = cell_x_position - (float)cell_x;
    float y_weight = cell_y_position - (float)cell_y;

    // Each cell weight grows as the position nears that cell.
    light[0] = 0;
    light[1] = 0;
    light[2] = 0;
    float share = added_light_share;
    bool is_cloud = is_cloud_used;
    add_cell_light(ground, cell_x, cell_y, (1 - x_weight) * (1 - y_weight), share, is_cloud,
                   light);
    add_cell_light(ground, cell_x + 1, cell_y, x_weight * (1 - y_weight), share, is_cloud, light);
    add_cell_light(ground, cell_x, cell_y + 1, (1 - x_weight) * y_weight, share, is_cloud, light);
    add_cell_light(ground, cell_x + 1, cell_y + 1, x_weight * y_weight, share, is_cloud, light);
}


// `grass_find_ground_light` stores in `light` the light at the map position (`x`, `y`) that the
// terrain draw uses, with the added light times `added_light_share`.
void grass_find_ground_light(const GroundTables *ground, float x, float y, float added_light_share,
                             float light[3]) {
    interpolate_ground_light(ground, x, y, added_light_share, true, light);
}


// `grass_find_steady_ground_light` stores in `light` the light at the map position (`x`, `y`)
// without the added light and the cloud level. Weapon fire and explosions add orange light to the
// added light table, and `grass_find_lit_ground_density` would read the lit ground as sand; the
// grass would then vanish in each flash. The cloud level scales the 3 channels alike and would not
// change the light color that the density reads.
void grass_find_steady_ground_light(const GroundTables *ground, float x, float y, float light[3]) {
    interpolate_ground_light(ground, x, y, 0, false, light);
}


// `get_cell_height` returns the height byte of the map cell (`cell_x`, `cell_y`).
static float get_cell_height(const GroundTables *ground, int cell_x, int cell_y) {
    return get_map_cell(ground, cell_x, cell_y)[CELL_HEIGHT];
}


// `grass_find_ground_height` returns the ground height at the map position (`x`, `y`), and stores
// in `slope` the ground slope there (height rise per meter, along the steepest direction). It
// matches the game's ground height (0x4e5e60). The game function costs far more to call for
// each tuft.
float grass_find_ground_height(const GroundTables *ground, float x, float y, float *slope) {
    // Position inside the map cell.
    float cell_x_position = x / MAP_CELL_METERS;
    float cell_y_position = y / MAP_CELL_METERS;
    int cell_x = (int)floorf(cell_x_position);
    int cell_y = (int)floorf(cell_y_position);
    float x_fraction = cell_x_position - (float)cell_x;
    float y_fraction = cell_y_position - (float)cell_y;

    // Like the game's ground height, each cell splits into two triangles along its diagonal from
    // (x0, y0) to (x1, y1), and the height is the plane of the triangle under the position:
    //
    //   (x0, y1) +-------+ (x1, y1)
    //            |     / |
    //            |   /   |   lower triangle: y fraction <= x fraction
    //            | /     |
    //   (x0, y0) +-------+ (x1, y0)
    //
    float corner_height = get_cell_height(ground, cell_x, cell_y);
    float far_corner_height = get_cell_height(ground, cell_x + 1, cell_y + 1);
    float x_rise;
    float y_rise;
    if (y_fraction <= x_fraction) {
        float east_height = get_cell_height(ground, cell_x + 1, cell_y);
        x_rise = east_height - corner_height;
        y_rise = far_corner_height - east_height;
    } else {
        float north_height = get_cell_height(ground, cell_x, cell_y + 1);
        x_rise = far_corner_height - north_height;
        y_rise = north_height - corner_height;
    }
    *slope = sqrtf(x_rise * x_rise + y_rise * y_rise) / MAP_CELL_METERS;
    return corner_height + x_rise * x_fraction + y_rise * y_fraction;
}


// `grass_find_cloud_level_range` stores the lowest and highest cloud map levels, from 0 to 1, in
// `lowest_level` and `highest_level`. It reads the cloud map without a test; the caller checks
// `is_cloud_on`. The switch is set only when the map exists.
void grass_find_cloud_level_range(const GroundTables *ground, float *lowest_level,
                                  float *highest_level) {
    int lowest = UINT8_MAX;
    int highest = 0;
    for (int entry_index = 0; entry_index < LIGHT_TABLE_SIDE * LIGHT_TABLE_SIDE; entry_index++) {
        int level = ground->cloud_map[entry_index];
        lowest = level < lowest ? level : lowest;
        highest = level > highest ? level : highest;
    }
    *lowest_level = (float)lowest / MAX_COLOR_LEVEL;
    *highest_level = (float)highest / MAX_COLOR_LEVEL;
}


// `grass_find_highest_ground` returns the highest height byte over all heightmap cells of the map.
float grass_find_highest_ground(const GroundTables *ground) {
    int highest = 0;
    for (int cell_index = 0; cell_index < MAP_SIDE_CELLS * MAP_SIDE_CELLS; cell_index++) {
        int height = ground->heightmap[cell_index * MAP_CELL_BYTES + CELL_HEIGHT];
        highest = height > highest ? height : highest;
    }
    return (float)highest;
}


// `find_session_environment` returns the environment object of the client session, or NULL
// without a session. The object holds the .ENV values of the mission.
static const void *find_session_environment(void) {
    const void *session_client = gc_read_pointer((const void *)SESSION_CLIENT_POINTER_ADDRESS, 0);
    if (!session_client)
        return NULL;
    const void *session = gc_read_pointer(session_client, CLIENT_SESSION);
    if (!session)
        return NULL;
    return gc_get_field_address(session, SESSION_ENVIRONMENT);
}


// `grass_read_environment_light` stores the red, green and blue levels of the mission's ambient
// and sun colors in `ambient` and `sun`. It returns false without a session, and leaves both
// unchanged.
bool grass_read_environment_light(float ambient[3], float sun[3]) {
    const void *environment = find_session_environment();
    if (!environment)
        return false;
    for (int channel = 0; channel < COLOR_CHANNELS; channel++) {
        ambient[channel] = gc_read_float(environment, ENVIRONMENT_AMBIENT + channel * FLOAT_BYTES);
        sun[channel] = gc_read_float(environment, ENVIRONMENT_SUN + channel * FLOAT_BYTES);
    }
    return true;
}


// `grass_read_environment_sun_direction` stores the mission's sun direction vector in `direction`.
// Returns false without a session, and leaves it unchanged.
bool grass_read_environment_sun_direction(float direction[3]) {
    const void *environment = find_session_environment();
    if (!environment)
        return false;
    for (int axis = 0; axis < SUN_DIRECTION_AXES; axis++) {
        int offset = ENVIRONMENT_SUN_DIRECTION + axis * FLOAT_BYTES;
        direction[axis] = gc_read_float(environment, offset);
    }
    return true;
}


// `read_environment_playfield` copies into `ground` the playfield square from `environment`, the
// session object that holds the .ENV values.
static void read_environment_playfield(GroundTables *ground, const void *environment) {
    ground->playfield_min_x = gc_read_float(environment, ENVIRONMENT_PLAYFIELD_X);
    ground->playfield_min_y = gc_read_float(environment, ENVIRONMENT_PLAYFIELD_Y);
    ground->playfield_side = gc_read_float(environment, ENVIRONMENT_PLAYFIELD_SIDE);
}


// `read_playfield` reads into `ground` the playfield square of the client session. Without a
// session, the square stays empty, and no ground counts as blocked.
static void read_playfield(GroundTables *ground) {
    ground->playfield_min_x = 0;
    ground->playfield_min_y = 0;
    ground->playfield_side = 0;
    const void *environment = find_session_environment();
    if (!environment)
        return;
    read_environment_playfield(ground, environment);
}


// `grass_read_session_playfield` reads the playfield square from the environment object inside
// the given `session`, without the client session pointer that `read_playfield` follows.
void grass_read_session_playfield(GroundTables *ground, const void *session) {
    read_environment_playfield(ground, gc_get_field_address(session, SESSION_ENVIRONMENT));
}


// `grass_read_ground_tables` fills `ground` from the game's settings block, terrain object and
// client session, with the terrain grid copy in place of the live grid. It returns false when the
// terrain object, its tile grid or its heightmap is missing, or when the map has no tiles.
bool grass_read_ground_tables(GroundTables *ground) {
    const void *settings = gc_read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    if (!settings)
        return false;
    ground->terrain = gc_read_pointer(settings, SETTINGS_TERRAIN);
    if (!ground->terrain)
        return false;

    ground->tile_count = gc_read_int(ground->terrain, TERRAIN_TILE_COUNT);
    ground->tile_grid = gc_read_pointer(ground->terrain, TERRAIN_TILE_GRID);
    // During the terrain draw, the fog of war puts its copy of the shown heights in place of the
    // heightmap pointer (terrain `+0x10`), and the cloud draw runs inside that draw. Read through
    // the pointer, the tables would hold the copy, with unexplored ground flattened.
    ground->heightmap = fog_read_true_heightmap(ground->terrain);
    ground->cloud_map = gc_read_pointer(ground->terrain, TERRAIN_CLOUD_MAP);
    ground->cloud_offset = gc_read_int(ground->terrain, TERRAIN_CLOUD_OFFSET);
    ground->cloud_speed = gc_read_float(ground->terrain, TERRAIN_CLOUD_SPEED);
    // Without a cloud map, the light uses the cloudless level; it would otherwise read through
    // a null pointer.
    ground->is_cloud_on = ground->cloud_map && gc_read_byte(settings, SETTINGS_IS_CLOUD_ON);
    ground->cloudless_level = gc_read_float((const void *)CLOUDLESS_LEVEL_ADDRESS, 0);
    ground->added_light = gc_get_field_address(ground->terrain, TERRAIN_ADDED_LIGHT);
    ground->terrain_grid = terrain_grid_copy;
    ground->world_color_table = gc_get_field_address(settings, SETTINGS_WORLD_COLOR_TABLE);
    ground->is_bump_on = gc_read_byte(settings, SETTINGS_IS_BUMP_ON) &&
                         gc_read_pointer(ground->terrain, TERRAIN_BUMP_TEXTURE);
    read_playfield(ground);
    return ground->tile_grid && ground->heightmap && ground->tile_count > 0;
}


// `grass_is_blocked_ground` returns true when the map position (`x`, `y`) lies inside the
// playfield, on a terrain grid cell that blocks every ground unit. The playfield test leaves out
// the ground outside it, where every cell blocks and the grass would otherwise vanish, and the
// ground within `PLAYFIELD_EDGE_MARGIN` of the playfield sides.
bool grass_is_blocked_ground(const GroundTables *ground, float x, float y) {
    float playfield_x = x - ground->playfield_min_x;
    float playfield_y = y - ground->playfield_min_y;
    float inner_side = ground->playfield_side - PLAYFIELD_EDGE_MARGIN;
    bool is_inside_x = playfield_x >= PLAYFIELD_EDGE_MARGIN && playfield_x < inner_side;
    bool is_inside_y = playfield_y >= PLAYFIELD_EDGE_MARGIN && playfield_y < inner_side;
    if (!is_inside_x || !is_inside_y)
        return false;

    // A playfield that reached past the grid edge would read past the grid copy.
    int cell_x = (int)(x / TERRAIN_GRID_CELL_METERS);
    int cell_y = (int)(y / TERRAIN_GRID_CELL_METERS);
    if (cell_x >= TERRAIN_GRID_SIDE || cell_y >= TERRAIN_GRID_SIDE)
        return false;
    int byte_index = cell_y * TERRAIN_GRID_ROW_BYTES + cell_x / TERRAIN_GRID_CELLS_PER_BYTE;
    int cell_slot = cell_x % TERRAIN_GRID_CELLS_PER_BYTE;
    uint32_t shift =
        (uint32_t)((TERRAIN_GRID_CELLS_PER_BYTE - 1 - cell_slot) * TERRAIN_GRID_CELL_BITS);
    uint32_t cell_value =
        ((uint32_t)ground->terrain_grid[byte_index] >> shift) & TERRAIN_GRID_CELL_MASK;
    return cell_value == BLOCKING_CELL_VALUE;
}


// `grass_read_ground_version` returns `ground_version`.
unsigned grass_read_ground_version(void) {
    return ground_version;
}
