#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include "mod.h"
#include "game_object.h"
#include "sky_color.h"
#include "../grass/grass_ground.h"

// Sky cloud color: while the `sky_cloud_skybox_color` setting is on, the clouds of clouds.c take
// their light color from the sky textures instead of the mission light. The mod records the
// textures that the sky draw binds, locks each one, and adds up its texels. The mean color of
// all texels, with its saturation raised, gives the cloud color.
//
// The game's texture bind (0x44eb30, thiscall on a device texture) runs for every game texture
// that a draw uses, and calls `SetTexture` only when the texture differs from the last bound
// one. A hook on `SetTexture` would then miss a sky texture that is still bound from an earlier
// draw. The hook replaces the first 9 bytes of the bind, the instructions `push esi`,
// `mov esi, ecx`, and `mov ecx, [0x6a8094]`. The bind passes the surface at device texture
// `+0x3c` to `SetTexture` (docs/game/drawing.md, "Textures").
#define BIND_TEXTURE_ADDRESS 0x44eb30
#define BIND_TEXTURE_STOLEN_BYTES 9
#define DEVICE_TEXTURE_SURFACE 0x3c
// The texture count of each sky model is not known (TODO: confirm); the two models in
// docs/game/drawing.md ("Sky") use at most 6 textures, and 16 leaves a margin.
#define MAX_SKY_TEXTURES 16
// Luminance of a color, with the ITU-R BT.601 luma weights.
#define RED_LUMINANCE_WEIGHT 0.299f
#define GREEN_LUMINANCE_WEIGHT 0.587f
#define BLUE_LUMINANCE_WEIGHT 0.114f
// Factor of each channel's distance from the luminance. The plain mean color of a blue sky looked
// gray on the shaded clouds. The factor is a first guess (TODO: confirm).
#define SATURATION_SCALE 1.8f
#define HALF_ALPHA 0.5f
#define BITS_PER_BYTE 8
#define WORD_BYTES 2
#define DWORD_BYTES 4

typedef void(THISCALL *BindTextureFunction)(void *device_texture);

// Place of one color channel in a texel, from the bit mask of the surface pixel format.
typedef struct {
    int shift;                                // position of the lowest mask bit
    uint32_t max_value;                       // mask shifted down; 0: no such channel
} ChannelFormat;

static BindTextureFunction original_bind_texture;
static bool is_capturing;                     // true during the sky draw, until sampled
static void *sky_textures[MAX_SKY_TEXTURES];  // device textures bound by the sky draw
static int sky_texture_count;
static bool is_sampled;                       // sky textures of the loaded map were read
static bool is_color_known;
static float cloud_color[COLOR_CHANNELS];     // red, green, and blue levels, 0 to 1
static double color_sums[COLOR_CHANNELS];     // red, green, and blue sums of the added texels
static double texel_count;                    // texels added to `color_sums`


// `is_texture_captured` returns true when `sky_textures` already holds `device_texture`.
static bool is_texture_captured(const void *device_texture) {
    for (int texture_index = 0; texture_index < sky_texture_count; texture_index++) {
        if (sky_textures[texture_index] == device_texture)
            return true;
    }
    return false;
}


// `hook_bind_texture` replaces the texture bind: during a capture, it records each new device
// texture, up to `MAX_SKY_TEXTURES`, then binds the texture as the game does.
static void THISCALL hook_bind_texture(void *device_texture) {
    bool is_new = is_capturing && !is_texture_captured(device_texture);
    if (is_new && sky_texture_count < MAX_SKY_TEXTURES) {
        sky_textures[sky_texture_count] = device_texture;
        sky_texture_count++;
    }
    original_bind_texture(device_texture);
}


// `make_channel_format` returns the shift and the largest value of the channel that the bit
// mask `mask` selects. A zero mask gives a channel with a largest value of 0.
static ChannelFormat make_channel_format(uint32_t mask) {
    ChannelFormat format = {
        .shift = 0,
        .max_value = 0,
    };
    if (mask == 0)
        return format;
    format.shift = __builtin_ctz(mask);
    format.max_value = mask >> format.shift;
    return format;
}


// `read_channel_level` returns the level of one channel of `texel`, from 0 to 1. A channel that
// the pixel format lacks reads as full level.
static float read_channel_level(uint32_t texel, const ChannelFormat *format) {
    if (format->max_value == 0)
        return 1;
    return (float)((texel >> format->shift) & format->max_value) / format->max_value;
}


// `read_texel` returns the texel in column `column` of the surface row `row`, for texels of 2 or
// 4 bytes. `memcpy` reads it without an unaligned pointer cast.
static uint32_t read_texel(const uint8_t *row, int column, int texel_bytes) {
    if (texel_bytes == WORD_BYTES) {
        uint16_t texel;
        memcpy(&texel, &row[column * WORD_BYTES], sizeof texel);
        return texel;
    }
    uint32_t texel;
    memcpy(&texel, &row[column * DWORD_BYTES], sizeof texel);
    return texel;
}


// `add_texel` adds the red, green, and blue levels `levels` of one texel to `color_sums`, and
// counts the texel in `texel_count`.
static void add_texel(const float levels[COLOR_CHANNELS]) {
    for (int channel = 0; channel < COLOR_CHANNELS; channel++)
        color_sums[channel] += levels[channel];
    texel_count++;
}


// `add_locked_texels` adds each texel of the locked surface `description` to `color_sums`. The
// rows lie `lPitch` bytes apart, and each texel takes `texel_bytes` bytes.
static void add_locked_texels(const DDSURFACEDESC2 *description, int texel_bytes) {
    const DDPIXELFORMAT *pixel_format = &description->ddpfPixelFormat;
    const ChannelFormat channel_formats[COLOR_CHANNELS] = {
        make_channel_format(pixel_format->dwRBitMask),
        make_channel_format(pixel_format->dwGBitMask),
        make_channel_format(pixel_format->dwBBitMask),
    };
    bool has_alpha = (pixel_format->dwFlags & DDPF_ALPHAPIXELS) != 0;
    ChannelFormat alpha_format = make_channel_format(pixel_format->dwRGBAlphaBitMask);

    // Texels below half alpha are left out as mostly transparent. TODO: confirm.
    const uint8_t *rows = description->lpSurface;
    for (DWORD row = 0; row < description->dwHeight; row++) {
        const uint8_t *row_bytes = &rows[row * description->lPitch];
        for (DWORD column = 0; column < description->dwWidth; column++) {
            uint32_t texel = read_texel(row_bytes, (int)column, texel_bytes);
            if (has_alpha && read_channel_level(texel, &alpha_format) < HALF_ALPHA)
                continue;
            float levels[COLOR_CHANNELS];
            for (int channel = 0; channel < COLOR_CHANNELS; channel++)
                levels[channel] = read_channel_level(texel, &channel_formats[channel]);
            add_texel(levels);
        }
    }
}


// `add_surface_texels` locks `surface` for reading and adds its texels to `color_sums`.
// It returns false when the lock fails or the surface holds no 16 or 32-bit RGB texels.
static bool add_surface_texels(IDirectDrawSurface7 *surface) {
    DDSURFACEDESC2 description = {
        .dwSize = sizeof description,
    };
    DWORD lock_flags = DDLOCK_WAIT | DDLOCK_READONLY;
    if (FAILED(surface->lpVtbl->Lock(surface, NULL, &description, lock_flags, NULL)))
        return false;

    // Only 16 and 32-bit RGB formats are read; the surface is unlocked in every case.
    const DDPIXELFORMAT *pixel_format = &description.ddpfPixelFormat;
    int texel_bytes = (int)pixel_format->dwRGBBitCount / BITS_PER_BYTE;
    bool is_rgb = (pixel_format->dwFlags & DDPF_RGB) != 0;
    bool is_known_size = texel_bytes == WORD_BYTES || texel_bytes == DWORD_BYTES;
    if (is_rgb && is_known_size)
        add_locked_texels(&description, texel_bytes);
    surface->lpVtbl->Unlock(surface, NULL);
    return is_rgb && is_known_size;
}


// `find_saturated_mean_color` writes into `color` the mean color of the added texels, with each
// channel moved `SATURATION_SCALE` times as far from the luminance and clamped to 0 to 1. It
// returns false when no texel was added.
static bool find_saturated_mean_color(float color[COLOR_CHANNELS]) {
    if (texel_count == 0)
        return false;
    float mean[COLOR_CHANNELS];
    for (int channel = 0; channel < COLOR_CHANNELS; channel++)
        mean[channel] = (float)(color_sums[channel] / texel_count);

    // Saturation raise of the mean color.
    float luminance = RED_LUMINANCE_WEIGHT * mean[0] + GREEN_LUMINANCE_WEIGHT * mean[1] +
                      BLUE_LUMINANCE_WEIGHT * mean[2];
    for (int channel = 0; channel < COLOR_CHANNELS; channel++) {
        float saturated = luminance + (mean[channel] - luminance) * SATURATION_SCALE;
        color[channel] = clamp_unit(saturated);
    }
    return true;
}


// `sample_sky_textures` reads the texels of the captured sky textures, keeps their saturated mean
// color in `cloud_color`, and logs the result. It marks the map as sampled even without a color;
// otherwise, each sky draw would lock the textures again.
static void sample_sky_textures(void) {
    memset(color_sums, 0, sizeof color_sums);
    texel_count = 0;
    int sampled_count = 0;
    for (int texture_index = 0; texture_index < sky_texture_count; texture_index++) {
        IDirectDrawSurface7 *surface =
            read_pointer(sky_textures[texture_index], DEVICE_TEXTURE_SURFACE);
        if (surface && add_surface_texels(surface))
            sampled_count++;
    }

    // Color of the sampled texels, then the log line.
    is_color_known = find_saturated_mean_color(cloud_color);
    is_sampled = true;
    if (!is_color_known) {
        write_log("clouds: no sky color, %d of %d sky textures read", sampled_count,
                  sky_texture_count);
        return;
    }
    write_log("clouds: sky color %.2f %.2f %.2f from %d of %d sky textures", cloud_color[0],
              cloud_color[1], cloud_color[2], sampled_count, sky_texture_count);
}


// `begin_sky_texture_capture` empties the list of sky textures and starts recording binds,
// unless the map was sampled or the bind hook failed.
void begin_sky_texture_capture(void) {
    sky_texture_count = 0;
    is_capturing = !is_sampled && original_bind_texture;
}


// `end_sky_texture_capture` stops recording binds and samples the recorded sky textures.
void end_sky_texture_capture(void) {
    if (!is_capturing)
        return;
    is_capturing = false;
    sample_sky_textures();
}


// `find_sky_cloud_color` copies `cloud_color` into `color` while it is known.
bool find_sky_cloud_color(float color[COLOR_CHANNELS]) {
    if (is_color_known)
        memcpy(color, cloud_color, sizeof cloud_color);
    return is_color_known;
}


// `forget_sky_cloud_color` makes the next capture sample the sky textures again.
void forget_sky_cloud_color(void) {
    is_sampled = false;
    is_color_known = false;
}


// `install_sky_texture_hook` hooks the texture bind and logs a failed hook.
void install_sky_texture_hook(InstallHookFunction install_hook) {
    original_bind_texture = install_hook(BIND_TEXTURE_ADDRESS, BIND_TEXTURE_STOLEN_BYTES,
                                         (const void *)hook_bind_texture);
    if (!original_bind_texture)
        write_log("hook of the texture bind failed: clouds keep the mission light color");
}
