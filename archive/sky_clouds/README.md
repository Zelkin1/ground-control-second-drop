# Clouds in the sky (archived)

This folder keeps the cloud layer that the mod drew in the sky. The mod build does not compile these files, and the release does not ship them. The user rejected the feature on 2026-12-03.

The layer covered the sky with soft, half-transparent clouds made from the cloud map of the terrain shadows. Each cloud lay straight above its shadow and drifted with it. The layer was drawn after the sky model and before the ground, through a hook of the sky draw (0x4477b0).

## Files

- `clouds.c` holds the sky draw hook and both layer types. The flat layer projects one vertex for each 12.5 m terrain cell on the processor. The textured layer is a world-space grid of 100 m cells, which the device projects. It draws `sky_cloud_layer_count` copies of the grid, `sky_cloud_layer_spacing` apart, each one shifted sideways by up to `sky_cloud_layer_shift`, with the cloud opacity shared out between them.
- `cloud_texture.c` and `cloud_texture.h` build the cloud texture at each map load: 512 × 512 texels with 10 mipmap levels, 4 texels for each cloud map entry, and value noise for small detail. The fill takes about 22 ms.
- `sky_color.c` and `sky_color.h` hook the game's texture bind (0x44eb30). They record the textures that the sky draw binds, once per map, and light the clouds with the mean color of their texels, made more vivid.

## Measured values

| Draw | Mean cost per frame |
|---|---|
| Flat layer | 2.3 to 3.8 ms |
| Textured layer, 1 layer | 0.21 ms |
| Textured layer, 4 layers | 0.70 ms |
| Textured layer, 8 layers | 1.37 ms |

## Use it again

1. Copy the five source files to `mod/graphics/clouds/`.
2. In `mod/build.sh`, add these files to `CORE_SOURCES`: `mod/graphics/clouds/clouds.c`, `mod/graphics/clouds/cloud_texture.c`, and `mod/graphics/clouds/sky_color.c`.
3. In `mod/core/mod.h`, add these items:
   - The setting ranges: `SKY_CLOUD_HEIGHT_MIN_METERS` 200 and `SKY_CLOUD_HEIGHT_MAX_METERS` 1000, `SKY_CLOUD_LAYER_MIN_COUNT` 1 and `SKY_CLOUD_LAYER_MAX_COUNT` 8, `SKY_CLOUD_LAYER_SPACING_MIN_METERS` 10 and `SKY_CLOUD_LAYER_SPACING_MAX_METERS` 100, and `SKY_CLOUD_LAYER_SHIFT_MIN_METERS` 0 and `SKY_CLOUD_LAYER_SHIFT_MAX_METERS` 200.
   - The `ModConfig` fields: `bool is_sky_clouds_on`, `bool is_sky_cloud_detail_on`, `bool is_sky_cloud_skybox_color_on`, `int sky_cloud_height_meters`, `int sky_cloud_layer_count`, `int sky_cloud_layer_spacing_meters`, and `int sky_cloud_layer_shift_meters`.
   - The declarations: `void install_cloud_hook(InstallHookFunction install_hook, const ModConfig *config)`, `void note_cloud_map_loaded(void)`, and `void release_cloud_texture(void)`.
   - `PROFILE_CLOUDS` after `PROFILE_TERRAIN_DRAW` in `ProfileSection`. Also add the name `"  clouds draw"` at the same place in `SECTION_NAMES` in `mod/core/profile_debug.c`.
4. In `mod/core/config.c`, add the flags `sky_clouds`, `sky_cloud_detail`, and `sky_cloud_skybox_color` (each with `.is_logged = true`). Also add the numbers `sky_cloud_height`, `sky_cloud_layer_count`, `sky_cloud_layer_spacing`, and `sky_cloud_layer_shift` with the ranges above.
5. In the `mod_config` defaults of `mod/core/core.c`, set the height to 300 m, the layer count to 4, the spacing to 30 m, and the shift to 40 m. Also add these calls:
   - `install_cloud_hook(host->install_hook, &mod_config)` in `start_core`, after `install_hardware_transform()`.
   - `note_cloud_map_loaded()` in `note_map_loaded_in_core`, after `note_grass_map_loaded`.
   - `release_cloud_texture()` in `stop_core`, before `stop_texture_switch()`.
6. In `mod/interface/menu/mod_options.c`, add a SKY / CIEL label after the tree rows. Under it, add these rows, all applied at Accept:
   - Check boxes "Clouds" / "Nuages", "Detailed clouds" / "Nuages détaillés", and "Cloud color from the sky" / "Couleur du ciel pour les nuages", each on by default.
   - Sliders "Cloud height" / "Altitude des nuages" (300 m), "Cloud layers" / "Couches de nuages" (4), "Cloud layer spacing" / "Écart des couches" (30 m), and "Cloud layer shift" / "Décalage des couches" (40 m).
7. Build the mod with `bash mod/build.sh`, and copy `build/mod/dist/gcsd_core.dll` to the game folder.

The code uses `clamp_unit` and `smooth_step` (grass_ground.h), `set_transform_states` and `restore_transform_states` (grass_draw.h), the scene view of `mod/graphics/scene_view.c`, and `draw_random_fraction` (sim.h). If later changes rename these functions, update the cloud files to match.
