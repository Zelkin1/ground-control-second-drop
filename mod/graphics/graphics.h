// This header declares what the rest of the mod uses from the graphics changes in mod/graphics/:
// the functions that install and remove their hooks and patches, that note map loads, frames,
// and dropships, and that read the fog of war and the texture mode. Each `stop*` function
// removes the patch or hook of its `install*` function before a core unload.
#pragma once

#include <windows.h>

#include "core_api.h"
#include "settings.h"

// Large fonts (fonts/hd_fonts.cpp).
namespace fonts {

// `fonts::installHooks` hooks the font load and 2D image draw: with a scaled interface and mod
// textures, text is drawn from `gcsd_hd_<font file name>`, 4 times the game size. Logs failures.
void installHooks(api::InstallHookFunction installGameHook);

}

// Grass near the camera (grass/grass.cpp, grass_trample.cpp, and grass_wind.cpp).
namespace grass {

// `grass::installHooks` hooks the lit model draw (0x42a2e0) and shadow part draw (0x450550), and
// stores `Config`. With `grass` on, tufts are drawn before the lit models. Logs failures.
void installHooks(api::InstallHookFunction installGameHook, const settings::ModConfig_ &Config);

// `grass::noteMapLoaded` makes the next grass draw resample the ground tiles and bump texture of
// the new map file `name`, and clears the unit tracks. Called at each map load.
void noteMapLoaded(const char *name);

// `grass::finishBuild` waits for the build jobs started by the previous grass draw, if any.
// Called before each frame update, before the fog and track changes, and before a core unload.
void finishBuild();

// `grass::noteTrampleFrame` records the tracks of visible vehicles and hovercraft, so that the
// grass bends on them. Called at each frame; outside a mission, it only forgets unit positions.
void noteTrampleFrame(bool isMission);

// `grass::noteDownwash` records a push of `strength` > 0 at (`x`, `y`) from the dropship `source`,
// bending the grass outward up to 120 m, fading 1.5 s after the final call; 32 sources at most.
void noteDownwash(const void *source, float x, float y, float strength);

// Game weeds (grass/game_weeds.cpp).

// `grass::installWeedHook` hooks the prop creation (0x4a4280) and stores `Config`, so that with
// `grass_hide_game_weeds` on, the weed props of later map loads are not created. Logs failures.
void installWeedHook(api::InstallHookFunction installGameHook, const settings::ModConfig_ &Config);

// `grass::logHiddenWeeds` logs how many weed props were left out since its previous call,
// and resets the count. Called at each map load.
void logHiddenWeeds();

}

// Fog of war (fog/fog_of_war.cpp, fog_minimap.cpp, and fog_models.cpp).
namespace fog {

// `fog::installHooks` hooks the terrain (0x43b7a0), scene model (0x42a750), and polygon (0x434910)
// draws, and stores `Config`. With `fog_of_war` on, unexplored ground turns black. Logs failures.
void installHooks(api::InstallHookFunction installGameHook, const settings::ModConfig_ &Config);

// `fog::installMinimapHook` hooks the minimap draw (0x4c92f0) and stores `Config`. With
// `fog_of_war` on, a cover darkens the minimap as the fog darkens the terrain. Logs failures.
void installMinimapHook(api::InstallHookFunction installGameHook,
                        const settings::ModConfig_ &Config);

// `fog::noteMapLoaded` makes the next mission frame mark all the ground as unexplored. Called at
// each map load, because the heightmap of a new map can lie at the address of the previous one.
void noteMapLoaded();

// `fog::noteFrame` marks the ground explored and seen in the view range of allied units and around
// the team's dropship landing points, once per frame. Outside a mission, draws are unchanged.
void noteFrame(bool isMission);

// `fog::noteMovingDropshipModels` notes the models of a landing, standing, or departing dropship
// (dropship_visual.cpp), shown at full light after the next `fog::noteFrame`; at most 32 a frame.
void noteMovingDropshipModels(const void *shipModel, const void *shadowModel);

// `fog::isGroundExplored` tells whether the local team and its allies explored (`x`, `y`): false
// off the map, true while `fog_of_war` is off or outside a mission.
bool isGroundExplored(float x, float y);

}

// Terrain (terrain/terrain_detail.cpp and terrain_renderer.cpp).
namespace terrain {

// `terrain::installDetailRange` patches the video options page builder (0x47e380), so that the
// "Terrain detail" slider ends at 1500 m, not 500 m. Logs it; patches nothing over other bytes.
void installDetailRange();
void stopDetailRange();

// `terrain::installRenderer` hooks the terrain tile draw (0x43c4c0) and quadtree walk (0x43bae0)
// and stores `Config`. With `terrain_renderer` on, one Direct3D call per texture draws the tiles.
void installRenderer(api::InstallHookFunction installGameHook, const settings::ModConfig_ &Config);

}

// Heal beams (effects/heal_beams.cpp).
namespace beams {

// `beams::installWidth` patches the client heal beam constructor (0x4d8ba0) and update (0x4d8d70)
// to draw the beams at half the game width. Logs it; patches nothing over other bytes.
void installWidth();
void stopWidth();

}

// Hardware vertex transform (hardware_transform.cpp).
namespace hardware {

// `hardware::install` hooks the device creation, so that the next device is the T&L HAL device
// when the card offers it, and logs the card. `hardware::stop` removes the hook.
void install();
void stop();

}

// Textures (textures/large_textures.cpp and texture_switch.cpp).
namespace tex {

// `tex::installLarge` patches the texture load (0x44e010) to load 3D textures up to 2048 pixels
// per side, not 256 (docs/game/drawing.md, "Textures"). Logs it; patches nothing over other bytes.
void installLarge();

// `tex::stopLarge` writes the game bytes back, so that a core loaded later without the feature
// loads textures of at most 256 pixels per side.
void stopLarge();

// Virtual key of the texture switch; core.cpp shows it in the HUD.
constexpr int switchKey = VK_F11;

// `tex::installSwitch` hooks the `CreateFileA` import, so that in original mode the hook reports
// replacement files as missing and the game reads its archives. A failure disables `switchKey`.
void installSwitch();

// `tex::noteSwitchFrame` switches the textures at a press of `switchKey`, and reloads at once
// each game texture that has a replacement .tga file. Called at each frame of a mission.
void noteSwitchFrame();

// `tex::stopSwitch` writes the game `CreateFileA` back into the import table. Otherwise, the game
// would call into the unloaded core.
void stopSwitch();

// `tex::isOriginalMode` returns whether a press of `switchKey` switched to the original textures;
// false at each core load.
bool isOriginalMode();

}
