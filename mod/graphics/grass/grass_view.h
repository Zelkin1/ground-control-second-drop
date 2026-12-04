#ifndef GRASS_VIEW_H
#define GRASS_VIEW_H

#include <stdbool.h>

#include "../scene_view.h"
#include "grass_wind.h"

// View of one frame: the game's world-to-clip matrix and projection values, the eye position,
// the map direction toward the right of the screen, the view planes, the values of the `grass_*`
// settings, the camera's fog color, and the wind of the frame (`read_grass_wind`). The projection
// gives screen pixels (`read_grass_view`).
typedef struct {
    SceneView scene;
    float right_x;                            // unit map direction, see `find_screen_right`
    float right_y;
    float range_meters;                       // grass range, a flat distance from the eye
    float range_fade_meters;                  // length of the fade at the end of the range
    float candidate_share;                    // share of the candidates of a cell that can grow
    float size_scale;                         // size factor of all tufts
    float brightness_scale;                   // tint factor of all tufts
    float gust_sheen_scale;                   // factor of the gust sheen, `grass_gust_sheen`
    float gust_sheen_fog_scale;               // factor on unseen ground, `grass_gust_sheen_fog`
    bool has_bare_patches;                    // `grass_sparsity` is above 0
    float bare_level;                         // patch noise level at the middle of the bare edge
    float bump_level;
    GrassWind wind;
    bool is_trample_on;                       // `grass_trample` setting
    float game_seconds;                       // game clock, for the track ages
} GrassView;

#endif
