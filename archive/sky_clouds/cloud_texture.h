#ifndef CLOUD_TEXTURE_H
#define CLOUD_TEXTURE_H

#include <stdint.h>
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

// The cloud texture (cloud_texture.c) holds the clouds of the whole cloud map, 4 texels per map
// entry along each side, with value noise for small-scale detail. The textured cloud layer of
// clouds.c repeats it with the cloud map. The texel alpha is the cloud alpha, and the texel
// color is a gray cloud shade.

// The flat cloud layer (clouds.c) and the texture make their clouds with these values. The cloud
// alpha rises from 0 at a cover of `COVER_START` to `MAX_CLOUD_ALPHA` at `COVER_END`. The shade
// falls from 1 at a cover of 0 to `1 - DENSE_SHADE` at a cover of 1; denser clouds are darker
// from below.
#define COVER_START 0.15f
#define COVER_END 0.85f
#define MAX_CLOUD_ALPHA 0.85f
#define DENSE_SHADE 0.35f

// `find_cloud_alpha` returns the cloud alpha for the cloud cover `cover`, from 0 to
// `MAX_CLOUD_ALPHA`.
float find_cloud_alpha(float cover);
// `find_cloud_shade` returns the light factor of the clouds at the cloud cover `cover`, from 1
// down to `1 - DENSE_SHADE`. A cover outside 0 to 1 is limited to that range.
float find_cloud_shade(float cover);

// Cloud cover of the loaded map. The cover of a cloud map level runs from 0 at `clear_level` to
// 1 at `clear_level - level_span`.
typedef struct {
    const uint8_t *cloud_map;                 // 128x128 cloud levels, row by row
    float clear_level;                        // brightest cloud map level, 0 to 1
    float level_span;                         // cloud level range of the map, above 0
} CloudCover;

// `find_cloud_texture` returns the cloud texture of `device`, and creates it at the first call for
// that device. It fills the texture from `cover` at the first call, and again when `cover`
// changes. It returns NULL when the creation or the fill failed, and does not try again until
// the device changes. The texture stays owned by cloud_texture.c, and `release_cloud_texture`
// (mod.h) releases it.
IDirectDrawSurface7 *find_cloud_texture(IDirect3DDevice7 *device, const CloudCover *cover);

// `forget_cloud_texture_fill` makes the next `find_cloud_texture` call fill the texture again.
// It is called at each map load: the cloud map of a new map could lie at the old address, and its
// cover could then compare equal to the old cover.
void forget_cloud_texture_fill(void);

#endif
