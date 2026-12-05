#ifndef GRASS_TRAMPLE_H
#define GRASS_TRAMPLE_H

// Vehicle tracks in the grass: `grass_note_trample_frame` (graphics.h) stamps the move direction
// of each vehicle and hovercraft into a grid of small map cells along its path, and the grass
// build (grass.c) bends the tufts on these cells toward it. The tufts bend down over 0.5 s after
// the first pass, and stand up again over 120 s after the last pass; both run slowly at the start
// and at the end. `grass_clear_trample_grid` removes all tracks at each map load, and a new load
// of the mod core starts without tracks.

#include <stdbool.h>

// Grass state at a track point: the unit map direction (map x, map y) of the grass lean, and the
// flat share, from 0 for upright grass to 1 for fully bent grass. After a pass in a new
// direction, the lean turns smoothly toward it. The flat share is scaled by the lean length.
// This scaling takes the grass through upright on a reversed pass.
typedef struct {
    float direction_x;
    float direction_y;
    float flat_share;
} TrampledGrass;

// `grass_clear_trample_grid` removes all tracks and forgets the last unit positions.
void grass_clear_trample_grid(void);

// `grass_find_trampled` stores in `trampled` the grass state at the map position (`x`, `y`), in
// meters, at the game clock `game_seconds`, and returns true where the grass is bent. It returns
// false where the grass stands, and outside the map. It only reads the grid.
// `grass_note_trample_frame` writes the grid at the frame end, and the grass build jobs call
// `grass_find_trampled` in parallel during the scene draw.
bool grass_find_trampled(float x, float y, float game_seconds, TrampledGrass *trampled);

#endif
