// This header declares what the rest of the mod uses from the graphics changes in mod/graphics/:
// the functions that install and remove their hooks and patches, and the functions that pass
// them map loads and frames.
#ifndef GRAPHICS_H
#define GRAPHICS_H

#include <stdbool.h>

#include "core_api.h"
#include "settings.h"

// `fonts_install_hd_font_hooks` hooks the font load and the 2D image draw (fonts/hd_fonts.c).
// While the interface is scaled and the mod textures show, the game text is then drawn from the
// large font images `gcsd_hd_<font file name>`, 4 times the game size, next to the game fonts.
void fonts_install_hd_font_hooks(InstallHookFunction install_hook);

// Grass near the camera (grass/grass.c).

// `grass_install_hook` hooks the draw of the lit models. While the `grass` setting is on, the
// hooked draw then draws grass blades first. A failed hook is only logged.
void grass_install_hook(InstallHookFunction install_hook, const ModConfig *config);
// `grass_note_map_loaded` makes the next grass draw sample the ground tiles and the bump
// texture of the new map file `map_name` again, and clears the unit tracks in the grass. It runs
// at each map load.
void grass_note_map_loaded(const char *map_name);
// `grass_finish_build` waits for the grass build jobs of the next frame. The grass draw starts
// these jobs when the computer has more than one logical processor. It runs at the end of each
// shown frame, before the fog of war and the tracks change, and before a core unload.
void grass_finish_build(void);
// `grass_note_trample_frame` records the tracks that the vehicles and hovercraft left since the
// last call (grass/grass_trample.c); the grass draw bends the tufts on them. It runs at each shown
// frame. Outside a mission (`is_mission` false), it only forgets the last unit positions.
void grass_note_trample_frame(bool is_mission);
// `grass_note_downwash` records a downwash at the map position (`x`, `y`) (grass/grass_wind.c).
// The grass, the detailed trees, and the procedural trees bend outward from it, strongest under
// it and not at all past 30 m. `source` only identifies the downwash between calls, and
// `strength` scales the push (1: default push). Each downwash fades out over 1.5 s after its last
// call. At most 8 are kept, and a new one is dropped while all 8 are active.
void grass_note_downwash(const void *source, float x, float y, float strength);

// Fog of war (fog/fog_of_war.c and fog_minimap.c).

// `fog_install_hook` hooks the terrain draw (0x43b7a0). While the `fog_of_war` setting is on,
// the hooked draw then draws the unexplored ground black and the unseen ground at half light.
// While `fog_of_war_gray_only` is on, the unexplored ground is drawn as unseen ground. It also
// hooks the scene model draw (0x42a750). The hooked model draw then leaves out the entity models
// and animated props on unexplored ground, and the enemy units on unseen ground. It keeps
// `config` for the settings. A failed hook is only logged.
void fog_install_hook(InstallHookFunction install_hook, const ModConfig *config);
// `fog_install_minimap_hook` hooks the minimap draw (0x4c92f0). While the `fog_of_war` setting
// is on, the map image then gets a black cover that darkens the ground as the terrain draw does,
// and a second pass that brightens the seen ground. A queued map image is also drawn opaque. A
// failed hook is only logged.
void fog_install_minimap_hook(InstallHookFunction install_hook, const ModConfig *config);
// `fog_note_map_loaded` makes the next mission frame mark all the ground of the new map as
// unexplored. It runs at each map load.
void fog_note_map_loaded(void);
// `fog_note_frame` marks the ground within the view range of each unit of the local player's
// team and its allied teams as explored and as seen in this frame; dead, inactive, and carried
// units are left out. The ground around the landing point of each game dropship of the team is
// seen too. Explored ground outside the seen ground is unseen. It runs at each shown frame.
// Outside a mission (`is_mission` false), the draws show all the ground.
void fog_note_frame(bool is_mission);
// `fog_note_moving_dropship_models` notes the ship and shadow models of a dropship visual that
// lands, stands, or takes off. The draws after the next `fog_note_frame` show them at full light
// on any ground. It runs at each update of such a visual (dropship_visual.c).
void fog_note_moving_dropship_models(void *ship_model, void *shadow_model);
// `fog_is_ground_explored` tells whether the map position (`x`, `y`) lies on ground that the units
// of the local player's team have explored, also when they do not see it in the current frame.
// Positions off the map count as unexplored. It returns true everywhere while the `fog_of_war`
// setting is off, and while the explored cells are not up to date for the current mission frame.
bool fog_is_ground_explored(float x, float y);

// Terrain and effects. Each `*_stop*` function removes the patch or hook of its `*_install*`
// function before a core unload.

// `terrain_install_detail_range` patches the video options page builder (0x47e380). The patched
// builder then gives the "Terrain detail" slider an upper end of 1500 m instead of 500 m. The
// slider sets the distance of full terrain detail. It logs whether the patch went in, and leaves
// the game code alone when its bytes differ from the expected ones (terrain/terrain_detail.c).
void terrain_install_detail_range(void);
void terrain_stop_detail_range(void);
// `heal_beams_install_beam_width` patches the client heal beam constructor (0x4d8ba0) and update
// (0x4d8d70). The patched functions then draw the beams at half the game width. It logs whether
// the patch went in, and leaves the game code alone when its bytes differ from the expected ones
// (effects/heal_beams.c).
void heal_beams_install_beam_width(void);
void heal_beams_stop_beam_width(void);
// `terrain_install_renderer` hooks the terrain tile draw and the quadtree walk. While
// `terrain_renderer` in `config` is on, the hooks draw the visible tiles with one Direct3D draw
// per tile texture. It keeps `config` and reads the setting at each frame
// (terrain/terrain_renderer.c).
void terrain_install_renderer(InstallHookFunction install_hook, const ModConfig *config);
// `hardware_transform_install` logs the graphics card. When the card lists the T&L HAL device
// with hardware transform, it hooks the Direct3D device creation, and the next device that the
// game creates is the T&L HAL device instead of the HAL device. It takes no setting
// (hardware_transform.c). The device already created stays after `hardware_transform_stop`.
void hardware_transform_install(void);
void hardware_transform_stop(void);

// Game weeds (grass/game_weeds.c) and detailed trees (trees/trees.c).

// `grass_install_game_weed_hook` hooks the prop creation (0x4a4280). While the
// `grass_hide_game_weeds` setting is on, the hooked creation then leaves out the weed props of the
// mission prop list. The setting takes effect at the next map load. A failed hook is only logged.
void grass_install_game_weed_hook(InstallHookFunction install_hook, const ModConfig *config);
// `grass_note_game_weeds_map_loaded` logs how many weed props were left out since its last call,
// and resets the count. It runs at each map load.
void grass_note_game_weeds_map_loaded(void);
// `trees_draw` draws the tree models of the frame's static model list as detailed trees, built by
// the mod, and takes those models out of the list, while the `detailed_trees` setting in
// `config` is on. It runs in the lit model draw hook (grass.c), before the game draws the list.
void trees_draw(const void *game_view, const ModConfig *config);
// `trees_note_map_loaded` makes the next frame with trees log how many tree models it replaced.
// It runs at each map load.
void trees_note_map_loaded(void);

// Procedural trees (trees/procedural_tree_draw.c). At each map load, the planting in
// mod/gameplay/procedural_trees.c clears the tree list, adds its trees, and sorts the list. The
// list is a static array: it needs no teardown, and it is empty after a core reload.

// The texture-only tree models of the base game that the procedural trees copy. The draw uses
// the texture and the size that each model file gives.
typedef enum {
    PROCEDURAL_TREE_D_TREE_02,
    PROCEDURAL_TREE_D_TREE_03,
    PROCEDURAL_TREE_D_TREE_14,
    PROCEDURAL_TREE_D_TREE_15,
    PROCEDURAL_TREE_D_BUSH_01,
    PROCEDURAL_TREE_MODEL_COUNT
} ProceduralTreeModel;

// One procedural tree, as `trees_add_procedural_tree` takes it.
typedef struct {
    float x;                     // map x of the tree foot
    float height;                // ground height at the tree foot
    float y;                     // map y of the tree foot
    float angle_radians;         // rotation around the vertical axis
    float size_deviation;        // -1 to 1, times `procedural_tree_size_variety`
    ProceduralTreeModel model;
} ProceduralTree;

// `trees_clear_procedural_trees` empties the tree list before a new map is planted.
void trees_clear_procedural_trees(void);
// `trees_add_procedural_tree` copies `tree` to the list. It returns false when the list already
// holds its limit of 200,000 trees.
bool trees_add_procedural_tree(const ProceduralTree *tree);
// `trees_sort_procedural_trees` sorts the list by blocks of 64 m and by model, and finds the
// height range of each block. It must run after the last `trees_add_procedural_tree` call of a
// map; otherwise, the draw would skip the unsorted trees.
void trees_sort_procedural_trees(void);
// `trees_draw_procedural_trees` draws the trees in view, at most 30,000 per frame, with the size,
// grass color, brightness, and wind settings in `config`. The trees bend in the grass gusts and
// the dropship downwash. It runs in the lit model draw hook (grass.c), after `trees_draw` and
// before the game draws the static models.
void trees_draw_procedural_trees(const void *game_view, const ModConfig *config);

// `textures_install_large` patches the gc.exe texture load (0x44e010). The patched load then
// loads 3D textures of up to 2048 pixels per side. The game limit is 256, and a larger image
// would show pure white on the model. The patch takes no setting and is always on.
// `textures_install_large` logs whether it went in, and leaves the game code alone when its bytes
// differ from the expected ones, as in another gc.exe build. docs/game/drawing.md, section
// "Textures", describes the load.
void textures_install_large(void);
// `textures_stop_large` writes the game bytes back before a core unload. A core without the
// feature then gets the game limit.
void textures_stop_large(void);

// Virtual key that switches between the original game textures and the replacement textures in
// data/textures. It has no setting in gcsd_settings.ini, and the HUD text in core.c shows it.
#define TEXTURE_SWITCH_KEY VK_F11

// `textures_install_texture_switch` hooks the gc.exe import of `CreateFileA`. In original mode,
// the hook reports the replacement files as missing, and the game reads the originals from its
// archives. Each core load starts in mod mode. If the hook fails, `TEXTURE_SWITCH_KEY` does
// nothing.
void textures_install_texture_switch(void);
// `textures_note_texture_switch_frame` runs each frame of a mission. A press of
// `TEXTURE_SWITCH_KEY` flips the mode, and reloads at once each game texture that has a
// replacement .tga file.
void textures_note_texture_switch_frame(void);
// `textures_stop_texture_switch` writes the game `CreateFileA` back into the import table before a
// core unload. Otherwise, the game would call into the freed core.
void textures_stop_texture_switch(void);
// `textures_is_original_texture_mode` returns whether `TEXTURE_SWITCH_KEY` has switched to the
// original game textures. Each core load starts with the mod textures.
bool textures_is_original_texture_mode(void);

#endif
