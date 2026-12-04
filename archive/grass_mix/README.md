# Grass blade mix (archived)

This folder keeps an experiment that is not part of the mod. The mod build does not compile these files, and the release does not ship them. The experiment was not accepted for the mod.

The experiment mixed four blade images of the game in the grass: W_WEEDS_02 (the image of the mod grass), D_WEEDS_01 (dense blades), D_WEEDS_03 (thin stalks) and JUNGLE_GRASS (tall, sparse blades). Each tuft took the blade type of the patch at its root. The patch centers lie on a grid of 30 m cells, one center at a random point in the middle of each cell, and each map point takes the type of the nearest center. A random shift of up to 3 m per tuft mixes the types along the patch borders.

## Files

- `grass_mix.c` and `grass_mix.h` hold the module. At the first grass draw after a core load, `prepare_blade_mix_texture` reads the four 64-pixel images with the game image loader and turns them into gray levels. It scales the dark images up to a mean level of 0.5, and writes the four images one above the other into `data/textures/gcsd_grass_mix.tga` in the game folder (64 × 256 pixels). `find_blade_type` gives the blade type at a map position, and `read_blade_levels` gives the mean level of a blade image, which divides the tint of its tufts.
- `integration.patch` holds the changes in the other mod files:
  - the `grass_mix` setting and its check box "Mixed grass" under GRASS;
  - the texture choice in `draw_grass` (grass.c);
  - the texture band and the tint levels of each blade type in `add_tuft` (grass_tuft.c);
  - the game image loader of grass_ground.c, made public;
  - `reload_game_texture` in texture_switch.c, which loads the written file again after a core load during a mission.

## Measured values

| Image | Mean gray level | Gain | Share of pixels that pass the alpha test |
|---|---|---|---|
| W_WEEDS_02 | 0.522 | 1.00 | 0.26 |
| D_WEEDS_01 | 0.275 | 1.82 | 0.27 |
| D_WEEDS_03 | 0.271 | 1.84 | 0.29 |
| JUNGLE_GRASS | 0.365 | 1.37 | 0.16 |

The mean gray levels count only the pixels that pass the alpha test (alpha of at least 0x60).

## Use it again

1. Copy `grass_mix.c` and `grass_mix.h` to `mod/graphics/grass/`.
2. From the repository root, run `git apply archive/grass_mix/integration.patch`. The patch fits the mod files of 2026-12-02. If later changes make it fail, apply its parts by hand.
3. Build the mod with `bash mod/build.sh`, and copy `build/mod/dist/gcsd_core.dll` to the game folder.
