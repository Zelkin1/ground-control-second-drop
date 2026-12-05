#ifndef TREE_SHAPE_H
#define TREE_SHAPE_H

#include <stdint.h>

#include "grass_draw.h"

// tree_shape.c builds the detailed trees in model space, each as a template that fits the size of
// a game tree model. trees.c places, lights, and draws the templates.

// Quad limits of one template. Each quad has `TREE_QUAD_VERTICES` vertices, as many as a grass
// tuft (`TUFT_VERTICES`) and in the same corner order, and is drawn as two triangles by
// `grass_draw_vertices`. The largest mangrove shapes use up to 746 bark and 320 leaf quads.
#define TREE_QUAD_VERTICES TUFT_VERTICES
#define MAX_TREE_BARK_QUADS 1200
#define MAX_TREE_LEAF_QUADS 400
#define MAX_TREE_BARK_VERTICES (MAX_TREE_BARK_QUADS * TREE_QUAD_VERTICES)
#define MAX_TREE_LEAF_VERTICES (MAX_TREE_LEAF_QUADS * TREE_QUAD_VERTICES)

// A point or direction in model space: `x` and `y` lie flat, and `height` points up.
typedef struct {
    float x;
    float height;
    float y;
} ModelPoint;

typedef struct {
    ModelPoint position;
    ModelPoint normal;        // for the lighting; the crown ellipsoid normal on leaf cards
    // Color factor, darker deep inside the crown and low in it: up to 1 on bark, and up to
    // 1 + `CARD_SHADE_VARIETY` (tree_shape.c) on leaf cards.
    float shade;
    float u;        // texture coordinates
    float v;
    float sway_length;        // wind move factor: card length at leaf tips; 0: no vertex move
    float sway_phase;         // card sway offset, in turns from 0 to 1
} TreeVertex;

// Size of a game tree model, in model units. Heights are measured from the model origin.
typedef struct {
    float trunk_bottom;        // height of the trunk foot, or of the stilt root ends
    float crown_bottom;        // height of the lowest leaves
    float crown_top;           // height of the highest leaves
    float crown_radius;        // flat crown radius, measured to the outer leaf card corners
    float crown_x;             // flat position of the crown center
    float crown_y;
    float stilt_root_top;           // height of the stilt root pyramid top; 0: no stilt roots
    float stilt_root_spread;        // flat reach of the stilt root pyramid from the vertical axis
} TreeSize;

// The bark and leaf quads of one tree, and the bounds of all its vertices.
typedef struct {
    TreeVertex bark_vertices[MAX_TREE_BARK_VERTICES];
    int bark_vertex_count;
    TreeVertex leaf_vertices[MAX_TREE_LEAF_VERTICES];
    int leaf_vertex_count;
    float flat_radius;        // largest flat distance from the model origin
    float lowest_height;
    float highest_height;
} TreeTemplate;

// `trees_build_tree_template` fills `tree` with a detailed tree that fits `size`. The same `seed`
// always gives the same tree, and different seeds give variants of it.
void trees_build_tree_template(const TreeSize *size, uint32_t seed, TreeTemplate *tree);

#endif
