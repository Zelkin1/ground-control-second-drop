#ifndef GRASS_SHADOWS_H
#define GRASS_SHADOWS_H

// The unit shadow capture for the grass draw: a hook on the game's shadow draw records the
// ground outline of each shadow polygon, and the grass draw darkens each tuft piece with a base
// line inside one. The models draw their shadows after the grass. The grass
// therefore tests the shadows that the previous scene draw recorded, and the shadow of a moving
// unit is one frame late on the grass. Positions are map positions in meters.

#include <stdbool.h>

#include "mod.h"

// Most shadow polygons that `pick_block_shadows` selects for one grass block.
#define MAX_BLOCK_SHADOWS 2048

// A recorded shadow polygon, defined in grass_shadows.c.
typedef struct ShadowPolygon ShadowPolygon;

// The shadow polygons near one grass block, which `pick_block_shadows` selects. Each build job
// keeps its own list, so jobs can work on different blocks at the same time.
typedef struct {
    const ShadowPolygon *polygons[MAX_BLOCK_SHADOWS];
    int polygon_count;
} BlockShadows;

// Most spans that `split_by_unit_shadow` writes for one line.
#define MAX_SHADOW_SPANS 32

// A piece of a line that lies wholly in or out of the unit shadows. Its ends are shares of the
// line length, from 0 at the line start to 1 at its end.
typedef struct {
    float start_share;
    float end_share;
    bool is_shaded;
} ShadowSpan;

// `install_shadow_capture_hook` hooks the game's shadow part draw (0x450550) with
// `install_hook`. Call it once, when the core loads. If the hook fails, it writes a log line,
// and the grass draws without unit shadows.
void install_shadow_capture_hook(InstallHookFunction install_hook);

// `start_shadow_frame` hands the shadows recorded since the last call to the shadow tests, and
// starts a new, empty recording. Call it once per scene draw, before the grass draw.
void start_shadow_frame(void);

// `pick_block_shadows` fills `shadows` with at most `MAX_BLOCK_SHADOWS` shadow polygons whose
// bounding boxes overlap the square block that spans `block_side` meters from (`block_min_x`,
// `block_min_y`) toward larger `x` and `y`. Call it once per grass block.
void pick_block_shadows(BlockShadows *shadows, float block_min_x, float block_min_y,
                        float block_side);

// `is_in_unit_shadow` tells whether the position lies inside one of the shadow polygons in
// `shadows`.
bool is_in_unit_shadow(const BlockShadows *shadows, float x, float y);

// `split_by_unit_shadow` cuts the line from (`start_x`, `start_y`) to (`end_x`, `end_y`) where
// it crosses the outlines of the polygons in `shadows`, and writes the pieces to `spans`, which
// holds `MAX_SHADOW_SPANS` entries. Returns the span count, at least 1. The spans run from the
// line start to its end without gaps, and neighbor spans differ in shade.
int split_by_unit_shadow(const BlockShadows *shadows, float start_x, float start_y, float end_x,
                         float end_y, ShadowSpan *spans);

#endif
