#ifndef GRASS_MIX_H
#define GRASS_MIX_H

// Grass blade mix: the tufts take one of several game blade images, by the map patch at their
// root. One texture holds the blade images one above the other, as gray levels.
#include <stdbool.h>

#define BLADE_TYPE_COUNT 4                    // blade images in the mix texture
// Mix texture file, relative to the game working folder data/.
#define BLADE_MIX_TEXTURE_PATH "textures/gcsd_grass_mix.tga"

// `prepare_blade_mix_texture` builds the mix texture from the game blade images and writes it to
// `BLADE_MIX_TEXTURE_PATH`, once per core load. It returns false when an image could not be read
// or the file could not be written; the grass then keeps one blade type.
bool prepare_blade_mix_texture(void);
// `find_blade_type` returns the blade type, from 0 to `BLADE_TYPE_COUNT` - 1, of the map point
// (`x`, `y`) in meters. Each point takes the type of the nearest patch center, with a random
// shift that mixes the types along the patch borders.
int find_blade_type(float x, float y);
// `read_blade_levels` returns the mean red, green, and blue levels, from 0 to 1, of the blade
// image `blade_type` in the mix texture. They are valid after `prepare_blade_mix_texture`
// returned true.
const float *read_blade_levels(int blade_type);

#endif
