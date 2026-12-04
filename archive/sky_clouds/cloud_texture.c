// Cloud texture: the textured cloud layer (clouds.c) draws its clouds from this texture, and
// repeats it with the cloud map. The texture upsamples the 128 by 128 cloud map of the loaded map
// to 512 by 512 texels with smooth curves, and value noise shifts the cloud cover of each texel
// for small-scale detail. The texel alpha holds the cloud alpha, and the texel color its shade.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include "mod.h"
#include "cloud_texture.h"
#include "../scene_view.h"
#include "../grass/grass_random.h"

// The texture has `TEXELS_PER_ENTRY` texels per cloud map entry along each side. Its mipmap
// chain has 10 levels, from 512 down to 1 texel on a side, and holds
// 512^2 + 256^2 + ... + 1^2 = (4^10 - 1) / 3 texels. The cloud map repeats across the map, and
// the upsampling wraps at its edges (`CLOUD_MAP_MASK`).
#define TEXTURE_SIDE_TEXELS 512
#define TEXTURE_LEVEL_COUNT 10
#define TEXTURE_TEXEL_COUNT 349525
#define CLOUD_MAP_SIDE 128                    // entries along each cloud map side
#define CLOUD_MAP_MASK (CLOUD_MAP_SIDE - 1)
#define TEXELS_PER_ENTRY 4
#define CATMULL_ROM_TAPS 4                    // levels of 2 entries on each side of a texel

// The noise sums 5 octaves. The first one has 32 lattice cells across the texture, 50 m each on
// the 1600 m cloud map, and each next one has twice as many cells and half the weight, down to
// 512 cells of 3.1 m. Their weighted average is stretched by `NOISE_CONTRAST` around
// `NOISE_MEAN`; without the stretch, it would stay close to the mean. These values are first
// guesses (TODO: confirm). Any other salt gives another noise pattern.
#define NOISE_OCTAVE_COUNT 5
#define FIRST_OCTAVE_PERIOD 32
#define OCTAVE_WEIGHT_FACTOR 0.5f
#define NOISE_CONTRAST 2.2f
#define NOISE_MEAN 0.5f
#define NOISE_SALT 0x5c1du
// The detail noise shifts the cloud cover of each texel by up to half of `DETAIL_COVER_RANGE`
// either way. The shift moves the cloud edges, where the cloud alpha rises with the cover from
// `COVER_START` to `COVER_END`. The range is a first guess (TODO: confirm).
#define DETAIL_COVER_RANGE 0.3f

// The texels hold the alpha, red, green, and blue bytes, from the highest byte down.
#define BOX_FILTER_TEXELS 4                         // 2 by 2 texels per texel of the next level
#define COLOR_CHANNELS 3
#define ALPHA_SHIFT 24
#define RED_SHIFT 16
#define GREEN_SHIFT 8
#define BYTE_MASK 0xffu

// Copy of `IID_IDirectDraw7` from ddraw.h. The build links no dxguid library, which would
// define it.
static const GUID DIRECTDRAW7_GUID = {
    0x15e65ec0, 0x3b9c, 0x11d2, {0xb9, 0x2f, 0x00, 0x60, 0x97, 0x97, 0xea, 0x5b}};

// Detail noise levels, 0 to 255, at the texel centers of the largest mipmap level, row by row.
// They do not depend on the map, and are built once.
static uint8_t detail_levels[TEXTURE_SIDE_TEXELS * TEXTURE_SIDE_TEXELS];
static bool is_detail_built;
// Cloud map levels, 0 to 1, upsampled along map x only: one row for each cloud map row, with one
// level for each texel column.
static float row_levels[CLOUD_MAP_SIDE][TEXTURE_SIDE_TEXELS];
// ARGB texels of all mipmap levels, largest level first. Each level is stored row by row, each
// row along map x, and starts right after the previous one.
static uint32_t texels[TEXTURE_TEXEL_COUNT];
static IDirectDrawSurface7 *cloud_texture;
static IDirect3DDevice7 *cloud_device;                // device that `cloud_texture` belongs to
static bool has_creation_failed;                      // for `cloud_device`, not retried
static bool is_texture_filled;
static CloudCover filled_cover;                       // cover that the texture was filled from


// `find_tiled_noise` returns the value noise at (`x`, `y`), in texture coordinates from 0 to 1,
// with `period` lattice cells across the texture: a level from 0 to 1. The lattice wraps at the
// texture edge, which makes the noise repeat without a seam.
static float find_tiled_noise(float x, float y, int period, uint32_t salt) {
    float cell_x_position = x * period;
    float cell_y_position = y * period;
    int corner_x = (int)floorf(cell_x_position);
    int corner_y = (int)floorf(cell_y_position);
    float x_share = smooth_step(0, 1, cell_x_position - corner_x);
    float y_share = smooth_step(0, 1, cell_y_position - corner_y);

    // The random levels at the four lattice corners around the point are blended with smooth
    // steps, as in `find_patch_noise`. A corner at `period` is the corner at 0.
    float corners[2][2];
    for (int row_index = 0; row_index < 2; row_index++) {
        for (int column_index = 0; column_index < 2; column_index++) {
            int lattice_x = (corner_x + column_index) % period;
            int lattice_y = (corner_y + row_index) % period;
            uint32_t state = hash_cell(lattice_x, lattice_y, salt);
            corners[row_index][column_index] = next_random(&state);
        }
    }
    float low_row = corners[0][0] + x_share * (corners[0][1] - corners[0][0]);
    float high_row = corners[1][0] + x_share * (corners[1][1] - corners[1][0]);
    return low_row + y_share * (high_row - low_row);
}


// `find_cloud_noise` returns the cloud noise level at (`x`, `y`), in texture coordinates: the
// weighted average of the tiled noise octaves, with its contrast raised and limited to 0 to 1.
static float find_cloud_noise(float x, float y) {
    float sum = 0;
    float weight_sum = 0;
    float weight = 1;
    int period = FIRST_OCTAVE_PERIOD;
    for (int octave_index = 0; octave_index < NOISE_OCTAVE_COUNT; octave_index++) {
        uint32_t salt = NOISE_SALT + (uint32_t)octave_index;
        sum += weight * find_tiled_noise(x, y, period, salt);
        weight_sum += weight;
        weight *= OCTAVE_WEIGHT_FACTOR;
        period *= 2;
    }
    float stretched = (sum / weight_sum - NOISE_MEAN) * NOISE_CONTRAST + NOISE_MEAN;
    return clamp_unit(stretched);
}


// `build_detail_levels` fills `detail_levels` with the cloud noise at each texel center, once.
// A texture filled again for a new map or device reuses them.
static void build_detail_levels(void) {
    if (is_detail_built)
        return;
    for (int row = 0; row < TEXTURE_SIDE_TEXELS; row++) {
        for (int column = 0; column < TEXTURE_SIDE_TEXELS; column++) {
            float x = (column + 0.5f) / TEXTURE_SIDE_TEXELS;
            float y = (row + 0.5f) / TEXTURE_SIDE_TEXELS;
            float level = find_cloud_noise(x, y) * MAX_COLOR_LEVEL;
            detail_levels[row * TEXTURE_SIDE_TEXELS + column] = (uint8_t)lrintf(level);
        }
    }
    is_detail_built = true;
}


// `find_catmull_rom` returns the Catmull-Rom curve through the 4 levels in `taps` at `share`, from
// 0 at `taps[1]` to 1 at `taps[2]`. The curve passes through each cloud map level, and the clouds
// then keep the level of their shadow at each cloud map entry.
static float find_catmull_rom(const float taps[CATMULL_ROM_TAPS], float share) {
    float slope_term = taps[2] - taps[0];
    float square_term = 2 * taps[0] - 5 * taps[1] + 4 * taps[2] - taps[3];
    float cube_term = 3 * (taps[1] - taps[2]) + taps[3] - taps[0];
    return taps[1] + 0.5f * share * (slope_term + share * (square_term + share * cube_term));
}


// `find_texel_share` returns where the center of texel `texel_index`, along one texture axis,
// lies between cloud map entry `texel_index / 4` and the next one, from 0 to 1. Entry `k` lies at
// texture coordinate `k / 128`, where the terrain draw puts its level, and the texel centers lie
// at `(texel_index + 0.5) / 512`: 0.125 to 0.875 of an entry past their entry.
static float find_texel_share(int texel_index) {
    int texel_in_entry = texel_index % TEXELS_PER_ENTRY;
    return (texel_in_entry + 0.5f) / TEXELS_PER_ENTRY;
}


// `build_row_levels` fills `row_levels` with the levels of `cloud_map` upsampled along map x:
// the Catmull-Rom curve through each cloud map row, at each texel column.
static void build_row_levels(const uint8_t *cloud_map) {
    for (int row = 0; row < CLOUD_MAP_SIDE; row++) {
        const uint8_t *entries = &cloud_map[row * CLOUD_MAP_SIDE];
        for (int column = 0; column < TEXTURE_SIDE_TEXELS; column++) {
            int entry_index = column / TEXELS_PER_ENTRY;
            float taps[CATMULL_ROM_TAPS];
            for (int tap_index = 0; tap_index < CATMULL_ROM_TAPS; tap_index++) {
                int tap_entry = (entry_index + tap_index - 1) & CLOUD_MAP_MASK;
                taps[tap_index] = entries[tap_entry] / MAX_COLOR_LEVEL;
            }
            row_levels[row][column] = find_catmull_rom(taps, find_texel_share(column));
        }
    }
}


// `make_channel_byte` returns the texel byte for the channel level `level`, limited to 0 to 1.
static uint8_t make_channel_byte(float level) {
    return (uint8_t)lrintf(clamp_unit(level) * MAX_COLOR_LEVEL);
}


// `find_cloud_alpha` returns the cloud alpha at the cloud cover `cover`, for the flat layer
// (clouds.c) and the texture alike.
float find_cloud_alpha(float cover) {
    return MAX_CLOUD_ALPHA * smooth_step(COVER_START, COVER_END, cover);
}


// `find_cloud_shade` returns the gray shade of a cloud at the cloud cover `cover`, for the flat
// layer (clouds.c) and the texture alike. Covers outside 0 to 1 get the shade of the nearest end.
float find_cloud_shade(float cover) {
    return 1 - DENSE_SHADE * clamp_unit(cover);
}


// `make_cloud_texel` returns the ARGB texel for the cloud map level `level`, with the cover shifted
// by the detail noise level `detail_level`. As in the flat layer (clouds.c), the alpha follows the
// cover, and denser clouds get a darker gray shade, which the vertex color of the layer tints.
static uint32_t make_cloud_texel(const CloudCover *cover, float level, uint8_t detail_level) {
    float cover_share = (cover->clear_level - level) / cover->level_span;
    float detail_shift = (detail_level / MAX_COLOR_LEVEL - NOISE_MEAN) * DETAIL_COVER_RANGE;
    float detailed_cover = cover_share + detail_shift;
    uint32_t alpha_byte = make_channel_byte(find_cloud_alpha(detailed_cover));
    uint32_t shade_byte = make_channel_byte(find_cloud_shade(detailed_cover));
    return alpha_byte << ALPHA_SHIFT | shade_byte << RED_SHIFT | shade_byte << GREEN_SHIFT |
           shade_byte;
}


// `build_first_level` fills the largest mipmap level in `texels` with the clouds of `cover`. The
// upsampling runs in two passes: `build_row_levels` along map x, then this function along map y,
// which takes fewer taps than one 4 by 4 filter at each texel.
static void build_first_level(const CloudCover *cover) {
    build_row_levels(cover->cloud_map);
    for (int row = 0; row < TEXTURE_SIDE_TEXELS; row++) {
        int entry_row = row / TEXELS_PER_ENTRY;
        float share = find_texel_share(row);
        for (int column = 0; column < TEXTURE_SIDE_TEXELS; column++) {
            float taps[CATMULL_ROM_TAPS];
            for (int tap_index = 0; tap_index < CATMULL_ROM_TAPS; tap_index++) {
                int tap_row = (entry_row + tap_index - 1) & CLOUD_MAP_MASK;
                taps[tap_index] = row_levels[tap_row][column];
            }
            int texel_index = row * TEXTURE_SIDE_TEXELS + column;
            float level = find_catmull_rom(taps, share);
            texels[texel_index] = make_cloud_texel(cover, level, detail_levels[texel_index]);
        }
    }
}


// `average_texels` returns the next-level texel for the 2 by 2 texels in `corners`: their rounded
// mean alpha, and each color channel averaged with the alpha as weight. A plain color mean would
// mix in the white of clear texels, and the edges of far clouds would look lighter.
static uint32_t average_texels(const uint32_t corners[BOX_FILTER_TEXELS]) {
    const int CHANNEL_SHIFTS[COLOR_CHANNELS] = {RED_SHIFT, GREEN_SHIFT, 0};
    int alpha_sum = 0;
    for (int corner_index = 0; corner_index < BOX_FILTER_TEXELS; corner_index++)
        alpha_sum += (int)(corners[corner_index] >> ALPHA_SHIFT);
    uint32_t alpha = (uint32_t)((alpha_sum + BOX_FILTER_TEXELS / 2) / BOX_FILTER_TEXELS);
    uint32_t texel = alpha << ALPHA_SHIFT;
    for (int channel_index = 0; channel_index < COLOR_CHANNELS; channel_index++) {
        int shift = CHANNEL_SHIFTS[channel_index];
        int weighted_sum = 0;
        int plain_sum = 0;
        for (int corner_index = 0; corner_index < BOX_FILTER_TEXELS; corner_index++) {
            int corner_level = (int)((corners[corner_index] >> shift) & BYTE_MASK);
            weighted_sum += corner_level * (int)(corners[corner_index] >> ALPHA_SHIFT);
            plain_sum += corner_level;
        }

        // Four fully clear corners have no alpha to weigh with, and take the plain mean.
        int level = (plain_sum + BOX_FILTER_TEXELS / 2) / BOX_FILTER_TEXELS;
        if (alpha_sum > 0)
            level = (weighted_sum + alpha_sum / 2) / alpha_sum;
        texel |= (uint32_t)level << shift;
    }
    return texel;
}


// `build_next_level` fills `next_texels` with the next mipmap level of the `side` by `side`
// level in `level_texels`. Each texel averages the 2 by 2 texels under it (`average_texels`).
static void build_next_level(const uint32_t *level_texels, int side, uint32_t *next_texels) {
    int next_side = side / 2;
    for (int row = 0; row < next_side; row++) {
        for (int column = 0; column < next_side; column++) {
            const uint32_t *low_row = &level_texels[2 * row * side + 2 * column];
            const uint32_t *high_row = &low_row[side];
            const uint32_t corners[BOX_FILTER_TEXELS] = {
                low_row[0],
                low_row[1],
                high_row[0],
                high_row[1],
            };
            next_texels[row * next_side + column] = average_texels(corners);
        }
    }
}


// `build_texels` fills `texels` with all mipmap levels of the cloud texture for `cover`.
static void build_texels(const CloudCover *cover) {
    build_detail_levels();
    build_first_level(cover);

    // Each level is built from the one before it, and is stored right after it.
    int level_start = 0;
    int side = TEXTURE_SIDE_TEXELS;
    for (int level_index = 1; level_index < TEXTURE_LEVEL_COUNT; level_index++) {
        int next_start = level_start + side * side;
        build_next_level(&texels[level_start], side, &texels[next_start]);
        level_start = next_start;
        side /= 2;
    }
}


// `find_direct_draw` returns the DirectDraw object that created the render target of `device`,
// with a reference that the caller releases, or NULL when it is not found.
static IDirectDraw7 *find_direct_draw(IDirect3DDevice7 *device) {
    IDirectDrawSurface7 *target = NULL;
    if (FAILED(device->lpVtbl->GetRenderTarget(device, &target)) || !target)
        return NULL;

    // `GetDDInterface` returns the object as `IUnknown`, which is then asked for the
    // `IDirectDraw7` interface.
    IUnknown *owner = NULL;
    HRESULT result = target->lpVtbl->GetDDInterface(target, (void **)&owner);
    target->lpVtbl->Release(target);
    if (FAILED(result) || !owner)
        return NULL;
    IDirectDraw7 *direct_draw = NULL;
    if (FAILED(owner->lpVtbl->QueryInterface(owner, &DIRECTDRAW7_GUID, (void **)&direct_draw)))
        direct_draw = NULL;
    owner->lpVtbl->Release(owner);
    return direct_draw;
}


// `fill_texture_level` copies the `side` by `side` texels in `level_texels` into the mipmap level
// `surface`. Returns false when the surface cannot be locked.
static bool fill_texture_level(IDirectDrawSurface7 *surface, const uint32_t *level_texels,
                               int side) {
    DDSURFACEDESC2 description = {
        .dwSize = sizeof description,
    };
    DWORD lock_flags = DDLOCK_WAIT | DDLOCK_WRITEONLY;
    if (FAILED(surface->lpVtbl->Lock(surface, NULL, &description, lock_flags, NULL)))
        return false;

    // The surface rows are `lPitch` bytes apart, which can be more than the row of texels.
    uint8_t *rows = description.lpSurface;
    for (int row = 0; row < side; row++) {
        uint32_t *row_texels = (uint32_t *)&rows[row * description.lPitch];
        memcpy(row_texels, &level_texels[row * side], (size_t)side * sizeof row_texels[0]);
    }
    surface->lpVtbl->Unlock(surface, NULL);
    return true;
}


// `fill_cloud_texture` writes all levels of `texels` into the mipmap chain of `texture`,
// walking from each level to the one attached to it. Returns false when a level is not found or
// not filled.
static bool fill_cloud_texture(IDirectDrawSurface7 *texture) {
    IDirectDrawSurface7 *level_surface = texture;
    int level_start = 0;
    int side = TEXTURE_SIDE_TEXELS;
    bool is_filled = true;
    for (int level_index = 0; level_index < TEXTURE_LEVEL_COUNT && is_filled; level_index++) {
        is_filled = fill_texture_level(level_surface, &texels[level_start], side);
        level_start += side * side;
        side /= 2;
        if (level_index == TEXTURE_LEVEL_COUNT - 1)
            break;

        // `GetAttachedSurface` adds a reference to the next level, and it is released once that
        // level is filled. The first level is `texture`, which keeps the creation reference.
        DDSCAPS2 level_caps = {
            .dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP,
        };
        IDirectDrawSurface7 *next_surface = NULL;
        HRESULT result =
            level_surface->lpVtbl->GetAttachedSurface(level_surface, &level_caps, &next_surface);
        if (level_surface != texture)
            level_surface->lpVtbl->Release(level_surface);
        level_surface = next_surface;
        if (FAILED(result) || !next_surface)
            return false;
    }
    if (level_surface != texture)
        level_surface->lpVtbl->Release(level_surface);
    return is_filled;
}


// `create_cloud_texture` creates the cloud texture for `device`, and leaves its mipmap levels
// unfilled (`refill_cloud_texture` fills them). Returns NULL when a step fails.
static IDirectDrawSurface7 *create_cloud_texture(IDirect3DDevice7 *device) {
    IDirectDraw7 *direct_draw = find_direct_draw(device);
    if (!direct_draw)
        return NULL;

    // A managed texture with 32-bit ARGB texels, 8 bits per channel. Direct3D keeps a copy of a
    // managed texture and restores it when the video memory is lost.
    DDSURFACEDESC2 description = {
        .dwSize = sizeof description,
        .dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_MIPMAPCOUNT,
        .dwWidth = TEXTURE_SIDE_TEXELS,
        .dwHeight = TEXTURE_SIDE_TEXELS,
        .dwMipMapCount = TEXTURE_LEVEL_COUNT,
        .ddsCaps = {
            .dwCaps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX,
            .dwCaps2 = DDSCAPS2_TEXTUREMANAGE,
        },
        .ddpfPixelFormat = {
            .dwSize = sizeof(DDPIXELFORMAT),
            .dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS,
            .dwRGBBitCount = 32,
            .dwRBitMask = 0x00ff0000,
            .dwGBitMask = 0x0000ff00,
            .dwBBitMask = 0x000000ff,
            .dwRGBAlphaBitMask = 0xff000000,
        },
    };
    IDirectDrawSurface7 *texture = NULL;
    HRESULT result = direct_draw->lpVtbl->CreateSurface(direct_draw, &description, &texture, NULL);
    direct_draw->lpVtbl->Release(direct_draw);
    if (FAILED(result) || !texture) {
        write_log("clouds: cloud texture not created (0x%08lx)", (unsigned long)result);
        return NULL;
    }
    write_log("clouds: cloud texture created");
    return texture;
}


// `is_same_cover` tells whether `cover` and `other_cover` give the same texture: the same cloud
// map address and level range.
static bool is_same_cover(const CloudCover *cover, const CloudCover *other_cover) {
    bool is_same_map = cover->cloud_map == other_cover->cloud_map;
    bool is_same_clear_level = cover->clear_level == other_cover->clear_level;
    return is_same_map && is_same_clear_level && cover->level_span == other_cover->level_span;
}


// `refill_cloud_texture` builds the texels for `cover`, writes them into `cloud_texture`, and logs
// the time that both steps took.
static void refill_cloud_texture(const CloudCover *cover) {
    double start_seconds = profile_now_debug();
    build_texels(cover);
    is_texture_filled = fill_cloud_texture(cloud_texture);
    filled_cover = *cover;

    // A texture that cannot be filled is released, and no new one is made for the same device.
    // Otherwise, each frame would build the texels again and log the failure.
    if (!is_texture_filled) {
        write_log("clouds: cloud texture not filled");
        cloud_texture->lpVtbl->Release(cloud_texture);
        cloud_texture = NULL;
        has_creation_failed = true;
        return;
    }
    double fill_milliseconds = (profile_now_debug() - start_seconds) * 1000;
    write_log("clouds: cloud texture filled in %.1f ms", fill_milliseconds);
}


// `find_cloud_texture` returns the cloud texture for `device`, creates it at the first call for
// that device, and fills it again when `cover` changes. After a failed creation or fill, it returns
// NULL until the device changes.
IDirectDrawSurface7 *find_cloud_texture(IDirect3DDevice7 *device, const CloudCover *cover) {
    // A new device can come with a new DirectDraw object, after the old object freed its
    // surfaces. The old texture is then dropped without a `Release` call; a call on a freed
    // surface could crash.
    if (device != cloud_device) {
        cloud_device = device;
        cloud_texture = NULL;
        has_creation_failed = false;
        is_texture_filled = false;
    }
    if (!cloud_texture && !has_creation_failed) {
        cloud_texture = create_cloud_texture(device);
        has_creation_failed = !cloud_texture;
        is_texture_filled = false;
    }
    if (!cloud_texture)
        return NULL;
    if (!is_texture_filled || !is_same_cover(cover, &filled_cover))
        refill_cloud_texture(cover);
    return cloud_texture;
}


// `forget_cloud_texture_fill` marks the texture as unfilled, for the next `find_cloud_texture`
// call to fill it again.
void forget_cloud_texture_fill(void) {
    is_texture_filled = false;
}


// `release_cloud_texture` releases the cloud texture before the core is unloaded. As in
// `find_cloud_texture`, a texture made for a device other than the present scene device is
// dropped without a `Release` call.
void release_cloud_texture(void) {
    if (cloud_texture && cloud_device == find_scene_device())
        cloud_texture->lpVtbl->Release(cloud_texture);
    cloud_texture = NULL;
    cloud_device = NULL;
}
