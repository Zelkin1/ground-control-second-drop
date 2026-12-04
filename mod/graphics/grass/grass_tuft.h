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
#define SIZE_PATCH_VARIETY 0.18f             // largest height change of a size patch, as a share

int add_tuft(const GrassView *view, const GroundSample *sample, const float light[3],
             WorldPoint root, uint32_t *random_state, float size_factor, float gust,
             const TrampledGrass *trampled, const GroundTables *ground,
             const BlockShadows *shadows, GrassVertex *vertices, int free_vertex_count);

#endif
