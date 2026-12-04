// Grass blade mix: `prepare_blade_mix_texture` turns four game blade images into gray levels and
// writes them into one texture, the atlas. `find_blade_type` picks the blade image of a tuft by
// the map patch at its root. The image loader comes from grass_ground.c, and the texture reload
// from texture_switch.c.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <windows.h>

#include "mod.h"
#include "grass_ground.h"
#include "grass_mix.h"
#include "grass_random.h"

// The atlas holds the blade images one above the other, with blade type 0 at the top. With one
// texture, the tufts of all types draw in one pass, in the order of the soft edge sort. The
// game's blade textures are 64 by 64 pixels with alpha.
#define BLADE_IMAGE_SIDE 64
#define ATLAS_WIDTH BLADE_IMAGE_SIDE
#define ATLAS_HEIGHT (BLADE_TYPE_COUNT * BLADE_IMAGE_SIDE)
#define RGBA_BYTES 4                          // red, green, blue, alpha
#define ALPHA_INDEX 3
#define LEVEL_CHANNELS 3                      // red, green, blue
#define ALPHA_TEST_LEVEL 0x60                 // lowest alpha that passes the grass alpha test
#define CLEAR_ALPHA 0
#define MAX_LEVEL 255.0f                      // highest color level
// The tuft tint carries the ground hue, and the blade images add only light and dark detail.
// The atlas holds the luminance of each image (Rec. 601 weights); with the colored images, the
// grass would turn yellow or green.
#define LUMA_RED 0.299f
#define LUMA_GREEN 0.587f
#define LUMA_BLUE 0.114f
// The tint is divided by the mean blade level, and a `D3DTOP_MODULATE2X` tint stops at 255. On
// bright ground, a dark blade image (D_WEEDS_01 and D_WEEDS_03 have a mean of 0.27) would need a
// higher tint. `copy_blade_image` scales darker images up to this mean.
#define MIN_MEAN_LEVEL 0.5f
#define TEXTURE_FOLDER "textures"

// TGA file header: the byte offsets of its fields, and their values for an uncompressed 32-bit
// image with 8 alpha bits.
#define TGA_HEADER_BYTES 18
#define TGA_IMAGE_TYPE_OFFSET 2               // offset of the image type
#define TGA_TRUE_COLOR 2                      // image type: uncompressed true color
#define TGA_WIDTH_OFFSET 12                   // offset, 16 bits little-endian
#define TGA_HEIGHT_OFFSET 14                  // offset, 16 bits little-endian
#define TGA_PIXEL_BITS_OFFSET 16              // offset of the bits per pixel
#define TGA_DESCRIPTOR_OFFSET 17              // offset of the image descriptor
#define TGA_BITS_PER_PIXEL 32
#define TGA_ALPHA_BITS 8                      // descriptor: 8 alpha bits, rows from the bottom up
#define BYTE_BITS 8
#define BYTE_MASK 0xff

// The patch centers lie on a lattice of 30 m cells, one center per cell. Before the nearest
// center is found, each point is shifted by up to 3 m along x and y, by a random offset that
// changes every 1/16 m.
#define BLADE_PATCH_METERS 30.0f
#define BLADE_BORDER_METERS 3.0f
#define JITTER_CELLS_PER_METER 16.0f
// The patch centers lie in the middle half of their lattice cells. The nearest center of a point
// then nearly always lies in one of the 2 by 2 cells around it, and 4 distance tests replace 9.
#define CENTER_MARGIN 0.25f                   // share of a cell side
#define CENTER_SPREAD 0.5f
// The two hash salts give the patch centers and the point shifts unrelated random numbers.
#define PATCH_SALT 0x2c1b3c6du
#define JITTER_SALT 0x297a2d39u

static const char *const BLADE_TEXTURE_PATHS[BLADE_TYPE_COUNT] = {
    "textures/W_WEEDS_02.tga",
    "textures/D_WEEDS_01.tga",
    "textures/D_WEEDS_03.tga",
    "textures/JUNGLE_GRASS.tga",
};

// `atlas_pixels` holds the atlas, top row first, in red, green, blue, alpha order, and
// `blade_levels` the mean level of each blade image in it. `is_atlas_tried` limits
// `prepare_blade_mix_texture` to one attempt per core load.
static uint8_t atlas_pixels[ATLAS_HEIGHT][ATLAS_WIDTH][RGBA_BYTES];
static float blade_levels[BLADE_TYPE_COUNT][LEVEL_CHANNELS];
static bool is_atlas_tried;
static bool is_atlas_ready;


// `find_luma` returns the luminance of the red, green, and blue levels of `pixel`, from 0 to 255.
static uint8_t find_luma(const uint8_t *pixel) {
    float luma = LUMA_RED * pixel[0] + LUMA_GREEN * pixel[1] + LUMA_BLUE * pixel[2];
    return (uint8_t)lrintf(fminf(luma, MAX_LEVEL));
}


// `copy_blade_image` copies the blade image `blade_type` into its band of the atlas as gray
// levels, and records its mean level in `blade_levels`. It returns false when the image cannot be
// read, is not 64 by 64 pixels with alpha, or has no pixel that passes the alpha test.
static bool copy_blade_image(int blade_type) {
    const char *path = BLADE_TEXTURE_PATHS[blade_type];
    int pixel_bytes;
    GameImage *image = load_game_image(path, &pixel_bytes);
    if (!image)
        return false;
    bool is_square = image->width == BLADE_IMAGE_SIDE && image->height == BLADE_IMAGE_SIDE;
    if (pixel_bytes != RGBA_BYTES || !is_square) {
        write_log("grass: %s is not a %d-pixel image with alpha", path, BLADE_IMAGE_SIDE);
        free_game_image(image);
        return false;
    }

    // The mean level counts only the pixels that pass the alpha test, the ones that show.
    int first_row = blade_type * BLADE_IMAGE_SIDE;
    double passing_sum = 0;
    int passing_count = 0;
    for (int y = 0; y < BLADE_IMAGE_SIDE; y++) {
        for (int x = 0; x < BLADE_IMAGE_SIDE; x++) {
            const uint8_t *pixel = &image->pixels[(y * BLADE_IMAGE_SIDE + x) * RGBA_BYTES];
            uint8_t *atlas_pixel = atlas_pixels[first_row + y][x];
            uint8_t luma = find_luma(pixel);
            for (int channel = 0; channel < LEVEL_CHANNELS; channel++)
                atlas_pixel[channel] = luma;
            atlas_pixel[ALPHA_INDEX] = pixel[ALPHA_INDEX];
            if (pixel[ALPHA_INDEX] >= ALPHA_TEST_LEVEL) {
                passing_sum += luma;
                passing_count++;
            }
        }
    }
    free_game_image(image);
    if (passing_count == 0) {
        write_log("grass: %s has no opaque pixel", path);
        return false;
    }

    // The gain lifts the mean level of a darker image to `MIN_MEAN_LEVEL`, and brighter images
    // keep their levels. Levels that would pass 255 stop there, which lowers the new mean.
    float gain = fmaxf(1, MIN_MEAN_LEVEL * MAX_LEVEL * passing_count / (float)passing_sum);
    passing_sum = 0;
    for (int y = 0; y < BLADE_IMAGE_SIDE; y++) {
        for (int x = 0; x < BLADE_IMAGE_SIDE; x++) {
            uint8_t *atlas_pixel = atlas_pixels[first_row + y][x];
            float scaled_level = fminf(atlas_pixel[0] * gain, MAX_LEVEL);
            uint8_t level = (uint8_t)lrintf(scaled_level);
            for (int channel = 0; channel < LEVEL_CHANNELS; channel++)
                atlas_pixel[channel] = level;
            if (atlas_pixel[ALPHA_INDEX] >= ALPHA_TEST_LEVEL)
                passing_sum += level;
        }
    }

    // Texture filtering blends the color of clear pixels into the blade edges. At any level other
    // than the mean blade level, the clear pixels would leave a dark or bright fringe there.
    uint8_t mean_level = (uint8_t)lrint(passing_sum / passing_count);
    for (int y = 0; y < BLADE_IMAGE_SIDE; y++) {
        for (int x = 0; x < BLADE_IMAGE_SIDE; x++) {
            uint8_t *atlas_pixel = atlas_pixels[first_row + y][x];
            if (atlas_pixel[ALPHA_INDEX] != CLEAR_ALPHA)
                continue;
            for (int channel = 0; channel < LEVEL_CHANNELS; channel++)
                atlas_pixel[channel] = mean_level;
        }
    }
    float mean_share = mean_level / MAX_LEVEL;
    for (int channel = 0; channel < LEVEL_CHANNELS; channel++)
        blade_levels[blade_type][channel] = mean_share;
    write_log("grass: blade type %d from %s, level %.3f after a gain of %.2f", blade_type, path,
              mean_share, gain);
    return true;
}


// `write_u16_le` writes `value` into `bytes` at `offset` as a 16-bit little-endian number.
static void write_u16_le(uint8_t *bytes, int offset, int value) {
    bytes[offset] = (uint8_t)(value & BYTE_MASK);
    bytes[offset + 1] = (uint8_t)((value >> BYTE_BITS) & BYTE_MASK);
}


// `write_atlas_file` writes the atlas to `BLADE_MIX_TEXTURE_PATH` as an uncompressed 32-bit TGA
// file. It returns false when the file cannot be created or written.
static bool write_atlas_file(void) {
    // The game reads `textures/...` files from its working folder (data/) before it looks in its
    // archives (texture_switch.c). The texture switch leaves files with the `gcsd_` prefix there.
    CreateDirectoryA(TEXTURE_FOLDER, NULL);
    FILE *file = fopen(BLADE_MIX_TEXTURE_PATH, "wb");
    if (!file)
        return false;

    // The header fields that stay 0 mean no image ID, no color map, and an image origin at 0, 0.
    uint8_t header[TGA_HEADER_BYTES] = {0};
    header[TGA_IMAGE_TYPE_OFFSET] = TGA_TRUE_COLOR;
    write_u16_le(header, TGA_WIDTH_OFFSET, ATLAS_WIDTH);
    write_u16_le(header, TGA_HEIGHT_OFFSET, ATLAS_HEIGHT);
    header[TGA_PIXEL_BITS_OFFSET] = TGA_BITS_PER_PIXEL;
    header[TGA_DESCRIPTOR_OFFSET] = TGA_ALPHA_BITS;
    bool is_written = fwrite(header, sizeof header, 1, file) == 1;

    // With this descriptor, the rows run from the bottom of the image up, as in the game's blade
    // textures. TGA stores each pixel as blue, green, red, alpha.
    for (int row = ATLAS_HEIGHT - 1; row >= 0 && is_written; row--) {
        uint8_t line[ATLAS_WIDTH][RGBA_BYTES];
        for (int x = 0; x < ATLAS_WIDTH; x++) {
            const uint8_t *pixel = atlas_pixels[row][x];
            line[x][0] = pixel[2];
            line[x][1] = pixel[1];
            line[x][2] = pixel[0];
            line[x][3] = pixel[ALPHA_INDEX];
        }
        is_written = fwrite(line, sizeof line, 1, file) == 1;
    }
    return fclose(file) == 0 && is_written;
}


// `prepare_blade_mix_texture` builds and writes the atlas at its first call only. Later calls
// return the first result, and a failed attempt is not retried.
bool prepare_blade_mix_texture(void) {
    if (is_atlas_tried)
        return is_atlas_ready;
    is_atlas_tried = true;
    for (int blade_type = 0; blade_type < BLADE_TYPE_COUNT; blade_type++) {
        if (!copy_blade_image(blade_type)) {
            write_log("grass: no blade mix, the grass keeps one blade type");
            return false;
        }
    }
    is_atlas_ready = write_atlas_file();
    if (!is_atlas_ready) {
        write_log("grass: cannot write data/%s, the grass keeps one blade type",
                  BLADE_MIX_TEXTURE_PATH);
        return false;
    }
    write_log("grass: blade mix texture written to data/%s", BLADE_MIX_TEXTURE_PATH);

    // The game keeps a loaded texture until the next mission load. Without the reload, after a
    // core load during a mission, the grass would still show the file that the earlier core
    // wrote, and its levels could differ from `blade_levels`.
    void *texture = load_game_texture(BLADE_MIX_TEXTURE_PATH);
    if (texture)
        reload_game_texture(texture);
    return true;
}


// `find_blade_type` shifts the point by the random offset of its jitter cell, then tests the
// patch centers of the 2 by 2 lattice cells around the shifted point.
int find_blade_type(float x, float y) {
    uint32_t jitter_state = hash_cell((int32_t)floorf(x * JITTER_CELLS_PER_METER),
                                      (int32_t)floorf(y * JITTER_CELLS_PER_METER), JITTER_SALT);
    float jitter_x = BLADE_BORDER_METERS * (2 * next_random(&jitter_state) - 1);
    float jitter_y = BLADE_BORDER_METERS * (2 * next_random(&jitter_state) - 1);
    float patch_x = (x + jitter_x) / BLADE_PATCH_METERS;
    float patch_y = (y + jitter_y) / BLADE_PATCH_METERS;

    // In lattice units, the first of the 2 by 2 cells is the one whose middle lies nearest to the
    // shifted point toward lower x and y.
    int first_cell_x = (int)floorf(patch_x - 0.5f);
    int first_cell_y = (int)floorf(patch_y - 0.5f);
    float nearest_distance_squared = INFINITY;
    int nearest_type = 0;
    for (int row = 0; row < 2; row++) {
        for (int column = 0; column < 2; column++) {
            int cell_x = first_cell_x + column;
            int cell_y = first_cell_y + row;
            uint32_t state = hash_cell(cell_x, cell_y, PATCH_SALT);
            float center_x = cell_x + CENTER_MARGIN + CENTER_SPREAD * next_random(&state);
            float center_y = cell_y + CENTER_MARGIN + CENTER_SPREAD * next_random(&state);
            int blade_type = (int)(next_random(&state) * BLADE_TYPE_COUNT);
            float offset_x = patch_x - center_x;
            float offset_y = patch_y - center_y;
            float distance_squared = offset_x * offset_x + offset_y * offset_y;
            if (distance_squared < nearest_distance_squared) {
                nearest_distance_squared = distance_squared;
                nearest_type = blade_type;
            }
        }
    }
    return nearest_type;
}


// `read_blade_levels` returns the row of `blade_levels` for `blade_type`.
const float *read_blade_levels(int blade_type) {
    return blade_levels[blade_type];
}
