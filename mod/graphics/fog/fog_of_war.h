#ifndef FOG_OF_WAR_H
#define FOG_OF_WAR_H

#include <stdbool.h>
#include <stdint.h>

// Fog of war (fog_of_war.c): the ground that the units of the local player's team have not seen
// yet is hidden, with the models and grass on it, and the ground that they do not see in the
// current frame is drawn darker.

// Game draw of a scene model list (cdecl: view).
typedef void (*DrawModelListFunction)(void *view);

// `fog_find_light_factor` returns the share of its light that the ground at the map position
// (`x`, `y`, in meters) keeps, where the light includes the cloud shadows of the terrain draw:
// 0 on unexplored ground and off the map, and 1 on seen ground, with soft edges in between. On
// unseen ground, the share is about 0.4, and it also cancels the cloud shadows. It returns 1
// everywhere while the `fog_of_war` setting is off, and outside a mission.
float fog_find_light_factor(float x, float y);

// `fog_find_cloudless_light` returns the share of its light that the ground at the map position
// (`x`, `y`) keeps, without cloud shadows: 0 on unexplored ground and off the map, 0.4 on unseen
// ground, and 1 on seen ground, with soft edges in between. The minimap cover and the static and
// scene models take this share. It returns 1 while the `fog_of_war` setting is off, and outside a
// mission.
float fog_find_cloudless_light(float x, float y);

// `fog_find_static_model_light_share` returns the share of full light, from 0 to 1, that
// `fog_draw_dimmed_static_models` gives a static model at the map position (`x`, `y`), including
// the fade of the `fog_of_war_fade` setting. Models drawn by the mod use it to match the static
// props. It returns 1 while the `fog_of_war` setting is off, and outside a mission.
float fog_find_static_model_light_share(float x, float y);

// `fog_find_seen_share` returns the seen level of the map position (`x`, `y`) in the current
// frame, from 0 on ground that no unit of the local player's team or its allies sees, to 1 on
// seen ground. It returns 0 while the `fog_of_war` setting is off, and outside a mission.
float fog_find_seen_share(float x, float y);

// `fog_find_shown_seen_share` returns the same seen level as `fog_find_seen_share`, except 1 while
// the `fog_of_war` setting is off, and outside a mission: all ground then counts as seen. The
// grass uses it to blend its gust sheen from the `grass_gust_sheen_fog` factor on unseen ground
// to the `grass_gust_sheen` factor on seen ground.
float fog_find_shown_seen_share(float x, float y);

// `fog_is_unit_hidden` tells whether the fog of war hides a unit of `unit_team` at the map
// position (`x`, `y`), with `unit_type` its unit type object: whether the unit is an animal or
// its team is not allied to the local player's team, and the ground there is unseen. It returns
// false while the `fog_of_war` setting is off, and outside a mission.
bool fog_is_unit_hidden(uint8_t unit_team, const void *unit_type, float x, float y);

// `fog_read_true_heightmap` returns the game's heightmap of `terrain`, also during the terrain
// draw, while the terrain heightmap pointer (`+0x10`) points to the shown copy of the fog of war.
const uint8_t *fog_read_true_heightmap(const void *terrain);

// `fog_draw_dimmed_static_models` calls `draw_models` for the static models of the scene. While
// the `fog_of_war` setting is on, it draws each model black on unexplored ground, at the unseen
// light on unseen ground, and at full light on seen ground, and leaves out the buildings on
// unexplored ground. With the `fog_of_war_fade` setting on, each change of model light fades over
// 0.5 s. A list of more than 8192 models is drawn unchanged. The game's list and color table are
// restored after the draw.
void fog_draw_dimmed_static_models(DrawModelListFunction draw_models, void *view);

// `fog_cover_minimap_after_image` draws the fog of war cover of the minimap (fog_minimap.c) once
// `item`, a queued 2D item that renderer slot 40 just drew, shows the map image that the last
// minimap draw queued. It also restores the alpha states that `fog_begin_minimap_image_draw`
// changed, and does nothing for other items. The slot 40 hook (hd_fonts.c) calls it after each
// item draw.
void fog_cover_minimap_after_image(const void *item);

// `fog_begin_minimap_image_draw` makes the map image of the minimap opaque while the `fog_of_war`
// setting is on: for `item`, the queued 2D item of that image, it sets the alpha of texture
// stage 0 to the vertex alpha alone. It does nothing for other items. The slot 40 hook
// (hd_fonts.c) calls it before each item draw.
void fog_begin_minimap_image_draw(const void *item);

#endif
