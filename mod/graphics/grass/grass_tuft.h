#ifndef GRASS_TUFT_H
#define GRASS_TUFT_H

#include <stdint.h>

#include "grass_draw.h"
#include "grass_ground.h"
#include "grass_shadows.h"
#include "grass_trample.h"
#include "grass_view.h"

#define MIN_TUFT_HEIGHT 1.25f
#define TUFT_HEIGHT_SPREAD 2.2f
#define SIZE_PATCH_VARIETY 0.18f        // largest height change of a size patch, as a share

// Wind at a tuft root, from `grass_find_gust` and `grass_find_downwash` (grass_wind.h).
typedef struct {
    float gust;                   // gust strength, from 0 to 1
    DownwashPush downwash;        // map push away from the dropships; length up to 2
} RootWind;

// `grass_add_tuft` writes the quads of one grass tuft at `root` into `vertices` and returns their
// vertex count, or 0 when a vertex lies outside the view. The tuft leans in the gust and the
// downwash of `root_wind`. `trampled` is NULL off tracks. The unit shadows cut the tuft into one
// quad per piece; when the pieces would need more than `free_vertex_count` vertices, the tuft
// stays one quad. The caller must leave room for at least
// `TUFT_VERTICES` vertices. The function advances `random_state`.
int grass_add_tuft(const GrassView *view, const GroundSample *sample, const float light[3],
                   WorldPoint root, uint32_t *random_state, float size_factor,
                   const RootWind *root_wind, const TrampledGrass *trampled,
                   const GroundTables *ground, const BlockShadows *shadows, GrassVertex *vertices,
                   int free_vertex_count);

#endif
