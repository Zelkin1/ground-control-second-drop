# Archived features

The features below were taken out of the mod. Their code is no longer in the working tree, but a Git tag keeps it in the folder `archive/`. The tag is `v1.4`, except for the texture remaster tool, which is at the tag `archive-texture-remaster`. The trees are at the tag `archive-trees`, in their original folders. No build compiles this code, and no release ships it.

To read one file, run `git show v1.4:<path>`, for example:

```bash
git show v1.4:archive/sky_clouds/README.md
```

To get back the whole folder of a feature, run `git checkout v1.4 -- archive/<folder>`. Remove the folder again with `git rm -r archive/<folder>` when you are done.

The "Use it again" steps in each README describe the code of release 1.4. These parts of the code changed after that release:

- Each setting is one row of the settings table in `mod/main/settings.c`. Add a row there, and a field in `ModConfig_` (`mod/core/settings.h`), in place of the old setting lists in `config.c` and `mod_options.c`.
- `mod/core/mod.h` was split: each folder has its own header, such as `mod/graphics/graphics.h` and `mod/interface/interface.h`. Declare new functions in the header of their folder.
- Game addresses and stolen byte counts are in the `mod/game/gc_*.h` headers. Move the addresses of an archived file there.
- The frame profiler is `mod/core/profiler.c` (it was `profile_debug.c`), and its functions start with `profiler_`.
- `mod/build.sh` compiles every `.c` file under `mod/`, so a copied file needs no entry in `CORE_SOURCES`.

## Features

| Feature | Folder at `v1.4` | Why it was archived | What it did |
|---|---|---|---|
| Clouds in the sky | `archive/sky_clouds/` | The user rejected it on 2026-12-03. | It drew a cloud layer in the sky, straight above the cloud shadows of the terrain, through a hook of the sky draw. |
| Ambient occlusion | `archive/ambient_occlusion/` | The effect was not visible in the game (2026-12-03). | It darkened the ambient light of each model vertex by the share of the sky that the vertex sees. A worker thread baked this share once per mesh. |
| Grass blade mix | `archive/grass_mix/` | The user did not accept it (2026-12-02). | It mixed four blade images of the game in the grass, in patches on a 30 m grid. |
| Large fonts (Orbitron) | `archive/large_fonts/` | The user asked to keep it out of the mod (2026-11-29). | It drew the game fonts again at 4 times their size in Orbitron Black. The large fonts in `mod/graphics/fonts/` are a later feature: they use upscaled copies of the game fonts. |
| Texture remaster (ComfyUI) | `archive/texture_remaster/` at the tag `archive-texture-remaster` | The user archived it on 2026-12-04, before the first run at 8 times the size finished. | It upscaled the W_MISSION6 sky, cloud skybox, and grass tuft textures 8 times through a local ComfyUI server, with matching skybox seams and the original grass alpha. |
| Trees | `mod/graphics/trees/`, `mod/gameplay/tree_removal.c`, and `mod/gameplay/procedural_trees.c` at the tag `archive-trees` | The user archived it on 2026-12-05. | It replaced the models of the large leafy trees and the mangroves with detailed models that moved in the wind. It could also remove the trees that the maps place, and fill the map with new trees, in woods with empty plains between them. |

## Files and steps

### Clouds in the sky

- `archive/sky_clouds/README.md`: the description, the measured costs, and the "Use it again" steps.
- `archive/sky_clouds/clouds.c`: the sky draw hook and both layer types.
- `archive/sky_clouds/cloud_texture.c` and `cloud_texture.h`: the cloud texture, built at each map load.
- `archive/sky_clouds/sky_color.c` and `sky_color.h`: the hook of the texture bind, which finds the sky color.

The cloud files use functions of `mod/graphics/grass/grass_ground.h` and `mod/graphics/scene_view.h`. Those functions are still in the mod, in the `grass::` and `scene::` namespaces, except two parts that only the clouds used: `grass_find_cloud_level_range` and the `cloud_speed` field of the ground tables. Copy them back from `mod/graphics/grass/grass_ground.c` at the tag `v1.5`.

### Ambient occlusion

This folder has no README.

- `archive/ambient_occlusion/ambient_occlusion.c`: the core module, with hooks of the mesh draw (0x4476c0) and of the vertex light (0x4398c0). The comment at the start of the file describes the method.
- `archive/ambient_occlusion/ao_bake.py` and `mod_parse.py`: an offline prototype of the bake, which reads the game model files.

To use it again, copy `ambient_occlusion.c` to `mod/graphics/`, move its addresses to `mod/game/gc_drawing.h`, and add the settings `ambient_occlusion` and `ambient_occlusion_strength` to the settings table. Then, in `mod/main/core.c`, call these functions of the file:

- `install_ambient_occlusion_hooks(host->loader_install_hook, &mod_config)` in `start_core`;
- `note_occlusion_map_loaded()` in `note_map_loaded_in_core`;
- `note_occlusion_frame(is_mission)` in the frame function;
- `stop_ambient_occlusion()` in `stopCore`.

### Grass blade mix

- `archive/grass_mix/README.md`: the description, the measured gray levels, and the "Use it again" steps.
- `archive/grass_mix/grass_mix.c` and `grass_mix.h`: the module.
- `archive/grass_mix/integration.patch`: the changes in the other mod files. It fits the code of 2026-12-02, so apply its parts by hand.

### Large fonts (Orbitron)

- `archive/large_fonts/README.md`: the description and the "Use it again" steps.
- `archive/large_fonts/make_hd_fonts.py`: the tool that draws the fonts again.
- `archive/large_fonts/hd_fonts.c`: the core module of that experiment.
- `archive/large_fonts/fonts/Orbitron.ttf` and `OFL.txt`: the font and its license (SIL Open Font License).

### Texture remaster (ComfyUI)

This tool is not part of the mod. It was in `tools/texture_remaster/`. Read its files with `git show archive-texture-remaster:<path>`.

- `archive/texture_remaster/README.md`: the set-up, the commands, the results, the open items, and the "Use it again" steps.
- `archive/texture_remaster/scripts/`: the runner, the skybox, grass, and color stages, the checks, and the workflow builder.
- `archive/texture_remaster/workflows/`: the ComfyUI interface workflows and API prompts.
- `archive/texture_remaster/tests/`: the CPU tests.

The models and the Tiled Diffusion node stayed in the ComfyUI Desktop install. The outputs and reports of the test runs are in `game_textures/remastered/`, which Git ignores.

### Trees

The tag `archive-trees` holds the whole mod with the trees, one commit before release 1.5. Read one file with `git show archive-trees:<path>`.

- `mod/graphics/trees/trees.c`: the draw of the detailed tree models, in place of the game models.
- `mod/graphics/trees/tree_shape.c` and `tree_shape.h`: the detailed tree models, built by the mod at each map load.
- `mod/graphics/trees/procedural_tree_draw.c`: the draw of the new trees.
- `mod/gameplay/procedural_trees.c`: the places of the new trees, in woods with empty plains between them.
- `mod/gameplay/tree_removal.c`: the removal of the map trees, with their blocked cells in the pathfinding map.
- `mod/game/gc_props.h`: the game addresses of the map props.
- `docs/PROCEDURAL_TREES.md`: the design of the new trees.

To use them again, follow these steps:

1. Run `git checkout archive-trees -- mod/graphics/trees mod/gameplay/tree_removal.c mod/gameplay/procedural_trees.c mod/game/gc_props.h`.
2. Run `git diff v1.5 archive-trees -- mod` to see the other lines that the archive removed. They include the TREES rows of the settings table, the `ModConfig_` fields, the profiler sections, the calls in `mod/main/core.c` and `mod/graphics/grass/grass.c`, and helper functions in `grass_ground.c`, `scene_view.c`, `fog_of_war.c`, and `mod/pathfinding/maps.c`.
3. Add these lines again by hand. The code around them can change after release 1.5, and the old lines could then no longer fit.
