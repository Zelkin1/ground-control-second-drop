// Tree shapes: `build_tree_template` builds one detailed tree in model space, as bark quads for
// the trunk and branches and leaf cards (flat textured quads) around them. trees.c places,
// lights, and draws the templates. Model `x` and `y` lie flat, and `height` points up.
//
// The crown is an ellipsoid built from the size of the game's tree model (trees.c). The trunk
// and each branch follow a quadratic Bezier curve, with a tube of quad rings around it. Every
// leaf card starts on the outer part of a branch or at the trunk top. Each leaf vertex takes the
// crown ellipsoid normal instead of its card normal; the lighting then follows the round crown
// shape. Vertices deep inside the crown and low in it get darker. Mangroves take the shape
// values of `MANGROVE_STYLE` instead of `BROADLEAF_STYLE`, and stand on stilt roots, with the
// trunk foot above the ground.
//
// The shape constants are first values, chosen on an offline render with the game textures.
// TODO: confirm them.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "tree_shape.h"
#include "../grass/grass_ground.h"
#include "../grass/grass_random.h"

#define FULL_TURN 6.28318531f
// Successive branches turn by the golden angle around the crown center. It spreads any number of
// them evenly, without a visible pattern.
#define GOLDEN_ANGLE 2.39996323f
// `normalize_point` returns its fallback for shorter vectors; dividing by their length would
// give a direction made of rounding errors, or an infinite one.
#define MIN_DIRECTION_LENGTH 1e-6f
// `find_ring_axes` crosses the tube direction with the `x` axis, and the result would shrink
// toward zero for a tube that points along `x`. When the `x` part of the unit direction passes
// this value, the `y` axis is used instead.
#define MAX_REFERENCE_ALIGNMENT 0.9f
// The salt keeps the template random numbers apart from other `hash_cell` sequences that start
// from the same numbers.
#define TEMPLATE_SALT 0x3c5au

// The trunk has 8 x 6 = 48 bark quads, and each branch, stilt root, and base root 4 x 3 = 12. A
// root fork has 3 x 2 = 6, and the rounded mangrove trunk foot 8 x 4 = 32. With 9 to 11
// branches, a broadleaf tree has at most 48 + 132 = 180 bark quads and 11 x 13 + 9 = 152 leaf
// cards. A mangrove has 18 to 20 branches, 15 to 21 stilt roots that can all fork, and 3 or 4
// base roots: at most 48 + 240 + 252 + 126 + 48 + 32 = 746 bark quads and 20 x 15 + 20 = 320
// leaf cards. Both trees fit in the `MAX_TREE_BARK_QUADS` and
// `MAX_TREE_LEAF_QUADS` limits; otherwise, quads would be left out.
#define TRUNK_SIDES 8
#define TRUNK_SEGMENTS 6
#define BRANCH_SIDES 4
#define BRANCH_SEGMENTS 3
#define MIN_BRANCH_COUNT 9
#define EXTRA_BRANCH_COUNT 3                    // random extra branches: 0 up to, not including, 3
#define LEAVES_PER_BRANCH 13
#define LEADER_LEAF_COUNT 9                     // leaf cards at the trunk top

// `crown_radius` (trees.c) is measured to the outer corners of the game's leaf cards, which stick
// out past the leafy part of their texture. The crown ellipsoid uses this share of it.
#define CROWN_RADIUS_SHARE 0.7f
#define TRUNK_RADIUS_SHARE 0.07f                // trunk foot radius, per unit of tree height
#define TRUNK_FOOT_FLARE 1.6f                   // widens the lowest trunk ring
#define TRUNK_TOP_RADIUS_SHARE 0.3f             // trunk top radius, per unit of foot radius
#define TRUNK_LEAN_SHARE 0.6f                   // trunk top moves this share toward crown center
#define TRUNK_TOP_RISE 0.25f                    // trunk top above crown center, in half heights
#define TRUNK_BEND_SHARE 0.05f                  // largest control point shift per flat axis,
                                                // per unit of trunk height
// The branch starts spread from 10% to 60% of the crown height, from the crown bottom.
#define BRANCH_START_LOW 0.1f
#define BRANCH_START_RANGE 0.5f
// The branch slope runs from -0.2 to 0.7: tip height over flat tip distance, in crown semi-axes.
#define BRANCH_LOWEST_RISE (-0.2f)
#define BRANCH_RISE_RANGE 0.9f
#define BRANCH_REACH 0.8f                       // tips lie on the crown shrunk to this share
#define BRANCH_MIN_CLIMB 0.1f                   // lowest tip climb, per unit of crown height
#define BRANCH_RADIUS_SHARE 0.5f                // branch start radius, per unit of trunk radius
#define BRANCH_TIP_RADIUS_SHARE 0.15f           // branch tip radius, per unit of start radius
#define BRANCH_BOW 0.15f                        // middle control point lift, per branch length

// Leaf anchors span the branch curve from 0.35 to its tip at 1, and the trunk curve from 0.8 to
// its top at 1.
#define LEAF_START 0.35f
#define LEAF_RANGE 0.65f
#define LEADER_LEAF_START 0.8f
#define LEADER_LEAF_RANGE 0.2f
#define CARD_SHADE_VARIETY 0.1f                 // largest random card shade change, either way
// Card lengths run from 0.38 to 0.6 flat crown radii.
#define LEAF_MIN_SIZE 0.38f
#define LEAF_SIZE_RANGE 0.22f
// Card width per unit of length. The leaf texture (`Nature_TreeLeafs_1.tga`) is 128 x 256
// pixels; wider cards would stretch it.
#define LEAF_ASPECT 0.5f
#define LEAF_UP_BIAS 0.35f                      // tilts the cards up from the crown normal
#define LEAF_TURN_JITTER 0.6f                   // largest random card tilt, per axis
#define LEAF_INSET 0.1f                         // card length share behind its anchor

// The game models `Nature_Treeflock_2` to `_4` stand on a wide square pyramid that shows
// mangrove stilt roots. Their detailed trees get thin roots from the trunk down to the ground
// instead, sized from the pyramid (`stilt_root_top` and `stilt_root_spread`, trees.c). As on a
// photo of real mangroves, the roots stand around the trunk like a tent; each tree has 15 to 21
// of them. Each root is nearly straight, with a random outward bow and sideways bend, and 40% of
// them fork near the ground. All root ends lie at `trunk_bottom`. TODO: confirm that it is the
// ground level of the model.
#define STILT_ROOT_MIN_COUNT 15
#define STILT_ROOT_EXTRA_COUNT 7                // random extra roots: 0 up to, not including, 7
#define STILT_ROOT_SIDES 4
#define STILT_ROOT_SEGMENTS 3
// The control point lies from 0.15 to 0.45 root drops (start height minus end height) below the
// root start. It stays above the straight line from start to end, which lies 0.5 drops below the
// start at the knee (`STILT_ROOT_KNEE`), and the root bows outward.
#define STILT_ROOT_MIN_CONTROL_DROP 0.15f
#define STILT_ROOT_CONTROL_DROP_RANGE 0.3f
// A fork leaves its root at the curve parameter 0.5 to 0.75, and ends 0.85 to 1.2 times as far
// from the model's vertical axis as the root end.
#define STILT_FORK_CHANCE 0.4f                  // share of the roots that fork
#define STILT_FORK_MIN_SHARE 0.5f
#define STILT_FORK_SHARE_RANGE 0.25f
#define STILT_FORK_TURN 0.4f                    // largest turn off the root direction, in radians
#define STILT_FORK_MIN_REACH 0.85f
#define STILT_FORK_REACH_RANGE 0.35f
#define STILT_FORK_CONTROL_DROP 0.3f            // control point drop, per unit of fork drop
#define STILT_FORK_RADIUS_SHARE 0.8f            // fork start radius, per unit of local root radius
#define STILT_FORK_SIDES 3
#define STILT_FORK_SEGMENTS 2
#define STILT_TRUNK_FOOT_SHARE 0.4f             // trunk foot height, per unit of `stilt_root_top`
// Roots start on the trunk from 0.5 to 1.2 times `stilt_root_top`, and end on the ground from 0.8
// to 1.6 times `stilt_root_spread` away from the model's vertical axis.
#define STILT_ROOT_LOWEST_START 0.5f
#define STILT_ROOT_START_RANGE 0.7f
#define STILT_ROOT_MIN_REACH 0.8f
#define STILT_ROOT_REACH_RANGE 0.8f
#define STILT_ROOT_ANGLE_JITTER 0.3f            // largest random turn, per unit of root spacing
#define STILT_ROOT_KNEE 0.5f                    // control point share of the flat root length
#define STILT_ROOT_BEND_JITTER 0.12f            // largest sideways control point shift, per unit
                                                // of root reach
#define STILT_ROOT_RADIUS_SHARE 0.4f            // root start radius, per unit of trunk foot radius
#define STILT_ROOT_TIP_SHARE 0.6f               // root end radius, per unit of start radius

// The mangrove values follow a photo of real mangroves: a slim trunk, upright branches, a round
// dense crown about as wide as tall, and light gray-brown bark. They were tuned on offline
// renders against the photo, and the look takes priority over the quad count.
#define MANGROVE_CROWN_RADIUS_SHARE 0.45f       // crown ellipsoid share of `crown_radius`
#define MANGROVE_TRUNK_RADIUS_SHARE 0.035f      // trunk foot radius, per unit of tree height
#define MANGROVE_MIN_BRANCH_COUNT 18
#define MANGROVE_LEAVES_PER_BRANCH 15
#define MANGROVE_LEADER_LEAF_COUNT 20           // leaf cards at the trunk top
// The branch starts spread from the crown bottom up to 45% of the crown height, and the branch
// slope runs from -0.9 to 1.
#define MANGROVE_BRANCH_START_LOW 0.0f
#define MANGROVE_BRANCH_START_RANGE 0.45f
#define MANGROVE_BRANCH_LOWEST_RISE (-0.9f)
#define MANGROVE_BRANCH_RISE_RANGE 1.9f
// This share of the branch slope follows the branch start order, and the rest is random. With
// fully random slopes, the crown would take a vase shape.
#define MANGROVE_RISE_ORDER_SHARE 0.7f
#define MANGROVE_BARK_SHADE 1.25f               // bark shade factor; lightens the bark

// `add_rounded_base` rounds the edge of the mangrove trunk foot with a quarter-circle fillet and
// closes it with a flat disc. The trunk would otherwise end in an open ring above the ground.
#define BASE_FILLET_SHARE 0.35f                 // fillet radius, per unit of trunk foot radius
#define BASE_FILLET_SEGMENTS 3
#define FILLET_TURNS 0.25f                      // fillet arc: a quarter turn
// Each mangrove also gets 3 or 4 base roots, from the trunk foot down to the ground 0.25 to 0.5
// times `stilt_root_spread` away from the model's vertical axis.
#define BASE_ROOT_MIN_COUNT 3
#define BASE_ROOT_EXTRA_COUNT 2                 // random extra roots: 0 up to, not including, 2
#define BASE_ROOT_START_SHARE 0.5f              // start offset from the trunk axis, per unit of
                                                // trunk foot radius
#define BASE_ROOT_MIN_REACH 0.25f
#define BASE_ROOT_REACH_RANGE 0.25f
#define BASE_ROOT_SPREAD_SHARE 0.2f             // control point share of the flat root length
#define BASE_ROOT_DROP_SHARE 0.5f               // control point drop, per unit of root drop

#define SHADE_MIN 0.45f                         // shade near the crown center
#define SHADE_DEPTH_START 0.2f                  // depth in semi-axes where the shade starts to
                                                // rise, up to 1 at the crown surface
#define HEIGHT_SHADE_MIN 0.8f                   // shade factor at the crown bottom, 1 at the top

// `Crown` is the crown ellipsoid.
typedef struct {
    ModelPoint center;
    float flat_radius;                          // horizontal semi-axis
    float half_height;                          // vertical semi-axis
    float bottom;                               // height of the lowest point
    float top;                                  // height of the highest point
    float height;                               // `top` minus `bottom`
} Crown;

// `Curve` is a quadratic Bezier curve from `start` to `end`, pulled toward `control`.
typedef struct {
    ModelPoint start;
    ModelPoint control;
    ModelPoint end;
} Curve;

// `TubeBase` is the rounded foot of a tube: its lowest ring and the fillet below it.
typedef struct {
    ModelPoint center;                          // center of the lowest tube ring
    ModelPoint up;                              // unit tube direction at its foot
    ModelPoint first_axis;                      // unit axes of the ring plane (`find_ring_axes`)
    ModelPoint second_axis;
    float radius;                               // radius of the lowest tube ring
    float fillet_radius;
} TubeBase;

// `TreeStyle` holds the shape values that differ between broadleaf trees and mangroves. The
// fields take the meaning of the constants that `BROADLEAF_STYLE` sets them to.
typedef struct {
    float crown_radius_share;
    float trunk_radius_share;
    float foot_flare;
    int min_branch_count;
    int extra_branch_count;
    int leaves_per_branch;
    int leader_leaf_count;
    float branch_start_low;
    float branch_start_range;
    float branch_lowest_rise;
    float branch_rise_range;
    float rise_order_share;                     // branch slope share that follows the start order
    float bark_shade;                           // factor on the shade of all bark vertices
} TreeStyle;

static const TreeStyle BROADLEAF_STYLE = {
    .crown_radius_share = CROWN_RADIUS_SHARE,
    .trunk_radius_share = TRUNK_RADIUS_SHARE,
    .foot_flare = TRUNK_FOOT_FLARE,
    .min_branch_count = MIN_BRANCH_COUNT,
    .extra_branch_count = EXTRA_BRANCH_COUNT,
    .leaves_per_branch = LEAVES_PER_BRANCH,
    .leader_leaf_count = LEADER_LEAF_COUNT,
    .branch_start_low = BRANCH_START_LOW,
    .branch_start_range = BRANCH_START_RANGE,
    .branch_lowest_rise = BRANCH_LOWEST_RISE,
    .branch_rise_range = BRANCH_RISE_RANGE,
    .rise_order_share = 0,
    .bark_shade = 1,
};

static const TreeStyle MANGROVE_STYLE = {
    .crown_radius_share = MANGROVE_CROWN_RADIUS_SHARE,
    .trunk_radius_share = MANGROVE_TRUNK_RADIUS_SHARE,
    .foot_flare = 1,
    .min_branch_count = MANGROVE_MIN_BRANCH_COUNT,
    .extra_branch_count = EXTRA_BRANCH_COUNT,
    .leaves_per_branch = MANGROVE_LEAVES_PER_BRANCH,
    .leader_leaf_count = MANGROVE_LEADER_LEAF_COUNT,
    .branch_start_low = MANGROVE_BRANCH_START_LOW,
    .branch_start_range = MANGROVE_BRANCH_START_RANGE,
    .branch_lowest_rise = MANGROVE_BRANCH_LOWEST_RISE,
    .branch_rise_range = MANGROVE_BRANCH_RISE_RANGE,
    .rise_order_share = MANGROVE_RISE_ORDER_SHARE,
    .bark_shade = MANGROVE_BARK_SHADE,
};


// `add_points` returns the sum of two points or vectors.
static ModelPoint add_points(ModelPoint first, ModelPoint second) {
    return (ModelPoint){
        .x = first.x + second.x,
        .height = first.height + second.height,
        .y = first.y + second.y,
    };
}


// `subtract_points` returns the vector from `second` to `first`.
static ModelPoint subtract_points(ModelPoint first, ModelPoint second) {
    return (ModelPoint){
        .x = first.x - second.x,
        .height = first.height - second.height,
        .y = first.y - second.y,
    };
}


// `scale_point` multiplies each coordinate of `point` by `factor`.
static ModelPoint scale_point(ModelPoint point, float factor) {
    return (ModelPoint){
        .x = point.x * factor,
        .height = point.height * factor,
        .y = point.y * factor,
    };
}


// `find_dot_product` returns the dot product of two vectors.
static float find_dot_product(ModelPoint first, ModelPoint second) {
    return first.x * second.x + first.height * second.height + first.y * second.y;
}


// `find_cross_product` returns the cross product of two vectors, with the coordinates in the order
// `x`, `height`, `y`.
static ModelPoint find_cross_product(ModelPoint first, ModelPoint second) {
    return (ModelPoint){
        .x = first.height * second.y - first.y * second.height,
        .height = first.y * second.x - first.x * second.y,
        .y = first.x * second.height - first.height * second.x,
    };
}


// `normalize_point` returns `point` scaled to length 1, or `fallback` when `point` is too short
// to give a direction.
static ModelPoint normalize_point(ModelPoint point, ModelPoint fallback) {
    float length = sqrtf(find_dot_product(point, point));
    if (length < MIN_DIRECTION_LENGTH)
        return fallback;
    return scale_point(point, 1 / length);
}


// `find_curve_point` returns the point of `curve` at the curve parameter `share`, from 0 at its
// start to 1 at its end. Values past 1 continue the curve beyond its end.
static ModelPoint find_curve_point(const Curve *curve, float share) {
    float rest = 1 - share;        // weight factor of the start point, squared below
    ModelPoint point = scale_point(curve->start, rest * rest);
    point = add_points(point, scale_point(curve->control, 2 * rest * share));
    return add_points(point, scale_point(curve->end, share * share));
}


// `find_curve_direction` returns the unit tangent of `curve` at the curve parameter `share`, or
// straight up where the tangent has no length.
static ModelPoint find_curve_direction(const Curve *curve, float share) {
    ModelPoint first_leg = subtract_points(curve->control, curve->start);
    ModelPoint second_leg = subtract_points(curve->end, curve->control);
    ModelPoint direction = add_points(scale_point(first_leg, 1 - share),
                                      scale_point(second_leg, share));
    ModelPoint up = {
        .height = 1,
    };
    return normalize_point(direction, up);
}


// `make_random_offset` returns a random vector with each coordinate from -1 to 1.
static ModelPoint make_random_offset(uint32_t *random_state) {
    return (ModelPoint){
        .x = next_signed_random(random_state),
        .height = next_signed_random(random_state),
        .y = next_signed_random(random_state),
    };
}


// `find_crown_offset` returns the offset of `point` from the crown center, in units of the crown
// semi-axes. Its length is 1 on the crown surface.
static ModelPoint find_crown_offset(const Crown *crown, ModelPoint point) {
    ModelPoint offset = subtract_points(point, crown->center);
    return (ModelPoint){
        .x = offset.x / crown->flat_radius,
        .height = offset.height / crown->half_height,
        .y = offset.y / crown->flat_radius,
    };
}


// `find_crown_normal` returns the unit normal at `point` of the ellipsoid that has the crown
// center and shape and passes through `point`.
static ModelPoint find_crown_normal(const Crown *crown, ModelPoint point) {
    // The ellipsoid gradient divides the crown offset by the semi-axes a second time.
    ModelPoint offset = find_crown_offset(crown, point);
    ModelPoint gradient = {
        .x = offset.x / crown->flat_radius,
        .height = offset.height / crown->half_height,
        .y = offset.y / crown->flat_radius,
    };
    ModelPoint up = {
        .height = 1,
    };
    return normalize_point(gradient, up);
}


// `find_shade` returns the color factor of a vertex at `point`, darker deep inside the crown and
// near its bottom. trees.c multiplies the vertex color by it.
static float find_shade(const Crown *crown, ModelPoint point) {
    ModelPoint offset = find_crown_offset(crown, point);
    float depth = sqrtf(find_dot_product(offset, offset));
    float depth_shade = SHADE_MIN + (1 - SHADE_MIN) * smooth_step(SHADE_DEPTH_START, 1, depth);
    float height_share = clamp_unit((point.height - crown->bottom) / crown->height);
    float height_shade = HEIGHT_SHADE_MIN + (1 - HEIGHT_SHADE_MIN) * height_share;
    return depth_shade * height_shade;
}


// `make_vertex` builds a tree vertex at `position`, with its shade.
static TreeVertex make_vertex(const Crown *crown, ModelPoint position, ModelPoint normal, float u,
                              float v) {
    return (TreeVertex){
        .position = position,
        .normal = normal,
        .shade = find_shade(crown, position),
        .u = u,
        .v = v,
    };
}


// `find_ring_axes` finds two unit axes, at right angles to each other and to the unit
// `direction`. They span the plane of a tube ring.
static void find_ring_axes(ModelPoint direction, ModelPoint *first_axis, ModelPoint *second_axis) {
    ModelPoint reference = {
        .x = 1,
    };
    if (fabsf(direction.x) > MAX_REFERENCE_ALIGNMENT) {
        reference.x = 0;
        reference.y = 1;
    }
    *first_axis = normalize_point(find_cross_product(direction, reference), reference);
    *second_axis = find_cross_product(direction, *first_axis);
}


// `make_ring_vertex` returns corner `side_index` of the tube ring at the curve parameter `share`
// of `center_curve`. Its normal points straight out from the curve; `u` runs around the ring and
// `v` along the tube. Corner `side_count` repeats corner 0 with `u` = 1 and closes the ring.
static TreeVertex make_ring_vertex(const Crown *crown, const Curve *center_curve, float share,
                                   float radius, int side_index, int side_count) {
    ModelPoint center = find_curve_point(center_curve, share);
    ModelPoint first_axis;
    ModelPoint second_axis;
    find_ring_axes(find_curve_direction(center_curve, share), &first_axis, &second_axis);
    float angle = FULL_TURN * side_index / side_count;
    ModelPoint first_part = scale_point(first_axis, cosf(angle));
    ModelPoint second_part = scale_point(second_axis, sinf(angle));
    ModelPoint normal = add_points(first_part, second_part);
    ModelPoint position = add_points(center, scale_point(normal, radius));
    return make_vertex(crown, position, normal, (float)side_index / side_count, share);
}


// `add_tube` adds the bark quads of a tube around `center_curve`, in `segment_count` segments of
// `side_count` sides. The radius changes linearly from `start_radius` to `end_radius`, and
// `foot_flare` widens the lowest ring.
static void add_tube(TreeTemplate *tree, const Crown *crown, const Curve *center_curve,
                     float start_radius, float end_radius, float foot_flare, int side_count,
                     int segment_count) {
    for (int segment_index = 0; segment_index < segment_count; segment_index++) {
        // Curve parameters and radii of the segment's lower and upper rings.
        float low_share = (float)segment_index / segment_count;
        float high_share = (float)(segment_index + 1) / segment_count;
        float low_radius = start_radius + (end_radius - start_radius) * low_share;
        float high_radius = start_radius + (end_radius - start_radius) * high_share;
        if (segment_index == 0)
            low_radius *= foot_flare;

        // The corners follow the order of `add_tuft` (grass_tuft.c), which `draw_grass_vertices`
        // expects: bottom left, bottom right, top left, top right.
        for (int side_index = 0; side_index < side_count; side_index++) {
            // A quad past the end of the bark list would overflow it; the rest of the tube is
            // left out.
            if (tree->bark_vertex_count + TREE_QUAD_VERTICES > MAX_TREE_BARK_VERTICES)
                return;
            TreeVertex *quad = &tree->bark_vertices[tree->bark_vertex_count];
            quad[0] = make_ring_vertex(crown, center_curve, low_share, low_radius, side_index,
                                       side_count);
            quad[1] = make_ring_vertex(crown, center_curve, low_share, low_radius, side_index + 1,
                                       side_count);
            quad[2] = make_ring_vertex(crown, center_curve, high_share, high_radius, side_index,
                                       side_count);
            quad[3] = make_ring_vertex(crown, center_curve, high_share, high_radius,
                                       side_index + 1, side_count);
            tree->bark_vertex_count += TREE_QUAD_VERTICES;
        }
    }
}


// `make_base_vertex` returns corner `side_index` of a ring on the fillet of `base`, at the arc
// angle `fillet_turns` from the lowest tube ring. Its normal points straight out from the fillet.
// Side view through the tube axis:
//
//    |        |    tube
//    |        |    lowest tube ring, at 0 turns
//     \      /     fillet: a quarter circle of radius `fillet_radius`
//      `----'      disc, at a quarter turn: `fillet_radius` narrower and lower than the ring
//
static TreeVertex make_base_vertex(const Crown *crown, const TubeBase *base, float fillet_turns,
                                   int side_index, int side_count) {
    // Unit flat direction of the corner from the ring center.
    float angle = FULL_TURN * side_index / side_count;
    ModelPoint first_part = scale_point(base->first_axis, cosf(angle));
    ModelPoint second_part = scale_point(base->second_axis, sinf(angle));
    ModelPoint around = add_points(first_part, second_part);

    // Point and normal on the quarter circle, in the plane of the tube direction and `around`.
    float fillet_angle = FULL_TURN * fillet_turns;
    float fillet_cosine = cosf(fillet_angle);
    float fillet_sine = sinf(fillet_angle);
    float ring_radius = base->radius - base->fillet_radius * (1 - fillet_cosine);
    float drop = base->fillet_radius * fillet_sine;
    ModelPoint ring_point = add_points(base->center, scale_point(around, ring_radius));
    ModelPoint position = subtract_points(ring_point, scale_point(base->up, drop));
    ModelPoint outward_part = scale_point(around, fillet_cosine);
    ModelPoint normal = subtract_points(outward_part, scale_point(base->up, fillet_sine));
    return make_vertex(crown, position, normal, (float)side_index / side_count, 0);
}


// `add_rounded_base` closes the foot of the tube around `center_curve`, whose lowest ring has
// `radius` and `side_count` sides. It adds the bark quads of a fillet below that ring, then a
// flat disc that closes the fillet.
static void add_rounded_base(TreeTemplate *tree, const Crown *crown, const Curve *center_curve,
                             float radius, int side_count) {
    TubeBase base = {
        .center = find_curve_point(center_curve, 0),
        .up = find_curve_direction(center_curve, 0),
        .radius = radius,
        .fillet_radius = radius * BASE_FILLET_SHARE,
    };
    find_ring_axes(base.up, &base.first_axis, &base.second_axis);

    // Fillet rings, in the corner order of `add_tube`. The ring at the larger arc angle lies
    // lower, and gives the bottom corners.
    for (int segment_index = 0; segment_index < BASE_FILLET_SEGMENTS; segment_index++) {
        float high_turns = FILLET_TURNS * segment_index / BASE_FILLET_SEGMENTS;
        float low_turns = FILLET_TURNS * (segment_index + 1) / BASE_FILLET_SEGMENTS;
        for (int side_index = 0; side_index < side_count; side_index++) {
            if (tree->bark_vertex_count + TREE_QUAD_VERTICES > MAX_TREE_BARK_VERTICES)
                return;
            TreeVertex *quad = &tree->bark_vertices[tree->bark_vertex_count];
            quad[0] = make_base_vertex(crown, &base, low_turns, side_index, side_count);
            quad[1] = make_base_vertex(crown, &base, low_turns, side_index + 1, side_count);
            quad[2] = make_base_vertex(crown, &base, high_turns, side_index, side_count);
            quad[3] = make_base_vertex(crown, &base, high_turns, side_index + 1, side_count);
            tree->bark_vertex_count += TREE_QUAD_VERTICES;
        }
    }

    // Disc slices, one per side, facing down. Each quad repeats the disc center in its two bottom
    // corners. `draw_grass_vertices` then draws one empty triangle and one slice from the center
    // to two neighboring ring corners.
    ModelPoint disc_offset = scale_point(base.up, base.fillet_radius);
    ModelPoint disc_center = subtract_points(base.center, disc_offset);
    ModelPoint down = scale_point(base.up, -1);
    for (int side_index = 0; side_index < side_count; side_index++) {
        if (tree->bark_vertex_count + TREE_QUAD_VERTICES > MAX_TREE_BARK_VERTICES)
            return;
        TreeVertex *quad = &tree->bark_vertices[tree->bark_vertex_count];
        float hub_u = (side_index + 0.5f) / side_count;
        TreeVertex hub = make_vertex(crown, disc_center, down, hub_u, 0);
        quad[0] = hub;
        quad[1] = hub;
        quad[2] = make_base_vertex(crown, &base, FILLET_TURNS, side_index, side_count);
        quad[3] = make_base_vertex(crown, &base, FILLET_TURNS, side_index + 1, side_count);
        tree->bark_vertex_count += TREE_QUAD_VERTICES;
    }
}


// `add_leaf_card` adds one leaf card near `anchor`. The card length axis points out from the
// crown and a little up, with a random tilt, and the card turns at random around that axis.
static void add_leaf_card(TreeTemplate *tree, const Crown *crown, ModelPoint anchor,
                          uint32_t *random_state) {
    // A card past the end of the leaf list would overflow it.
    if (tree->leaf_vertex_count + TREE_QUAD_VERTICES > MAX_TREE_LEAF_VERTICES)
        return;

    // Card axes.
    ModelPoint up = {
        .height = 1,
    };
    ModelPoint outward = find_crown_normal(crown, anchor);
    ModelPoint up_tilt = scale_point(up, LEAF_UP_BIAS);
    outward = normalize_point(add_points(outward, up_tilt), up);
    ModelPoint jitter = scale_point(make_random_offset(random_state), LEAF_TURN_JITTER);
    ModelPoint length_axis = normalize_point(add_points(outward, jitter), up);
    ModelPoint side_reference = make_random_offset(random_state);
    ModelPoint fallback_side = {
        .x = 1,
    };
    ModelPoint side_axis = normalize_point(find_cross_product(length_axis, side_reference),
                                           fallback_side);

    // Card corners; the card base lies a little behind the anchor, toward the crown inside.
    float card_length = crown->flat_radius *
                        (LEAF_MIN_SIZE + LEAF_SIZE_RANGE * next_random(random_state));
    float half_width = card_length * LEAF_ASPECT / 2;
    ModelPoint base = subtract_points(anchor, scale_point(length_axis, card_length * LEAF_INSET));
    ModelPoint tip = add_points(base, scale_point(length_axis, card_length));
    ModelPoint side = scale_point(side_axis, half_width);

    // The corners follow the order of `add_tuft` (grass_tuft.c), which `draw_grass_vertices`
    // expects: bottom left, bottom right, top left, top right. The game loads TGA images with the
    // top row first (docs/game/drawing.md, "Image loaders"), and `v` = 0 is the top row of the
    // leaf image. The tip corners take it; the top of the leaf image then lies at the card tip.
    TreeVertex *quad = &tree->leaf_vertices[tree->leaf_vertex_count];
    const ModelPoint corners[TREE_QUAD_VERTICES] = {
        subtract_points(base, side),
        add_points(base, side),
        subtract_points(tip, side),
        add_points(tip, side),
    };
    const float corner_u[TREE_QUAD_VERTICES] = {0, 1, 0, 1};
    const float corner_v[TREE_QUAD_VERTICES] = {1, 1, 0, 0};
    // Only the tip corners sway in the wind (trees.c), scaled by the card length; the base corners
    // stay on the branch. One random shade and one sway phase apply to the whole card, which then
    // stays flat as it moves.
    const float corner_sway_share[TREE_QUAD_VERTICES] = {0, 0, 1, 1};
    float card_shade = 1 + CARD_SHADE_VARIETY * next_signed_random(random_state);
    float sway_phase = next_random(random_state);
    for (int corner_index = 0; corner_index < TREE_QUAD_VERTICES; corner_index++) {
        ModelPoint corner = corners[corner_index];
        TreeVertex vertex = make_vertex(crown, corner, find_crown_normal(crown, corner),
                                        corner_u[corner_index], corner_v[corner_index]);
        vertex.shade *= card_shade;
        vertex.sway_length = card_length * corner_sway_share[corner_index];
        vertex.sway_phase = sway_phase;
        quad[corner_index] = vertex;
    }
    tree->leaf_vertex_count += TREE_QUAD_VERTICES;
}


// `make_crown` builds the crown ellipsoid from the tree `size` and the crown radius share of
// `style`. Its center lies halfway between `crown_bottom` and `crown_top`.
static Crown make_crown(const TreeSize *size, const TreeStyle *style) {
    float crown_height = size->crown_top - size->crown_bottom;
    float half_height = crown_height / 2;
    float radius_share = style->crown_radius_share;
    return (Crown){
        .center = {
            .x = size->crown_x,
            .height = size->crown_bottom + half_height,
            .y = size->crown_y,
        },
        .flat_radius = size->crown_radius * radius_share,
        .half_height = half_height,
        .bottom = size->crown_bottom,
        .top = size->crown_top,
        .height = crown_height,
    };
}


// `make_trunk_curve` returns the trunk curve, from the trunk foot at `foot_height` on the model's
// vertical axis up to a point above the crown center. The trunk leans toward the crown, with a small random bend.
static Curve make_trunk_curve(float foot_height, const Crown *crown, uint32_t *random_state) {
    ModelPoint foot = {
        .height = foot_height,
    };
    ModelPoint top = {
        .x = crown->center.x * TRUNK_LEAN_SHARE,
        .height = crown->center.height + crown->half_height * TRUNK_TOP_RISE,
        .y = crown->center.y * TRUNK_LEAN_SHARE,
    };

    // The control point moves only sideways from the middle. The trunk height then changes
    // linearly along the curve, which `add_branch` relies on.
    float bend = (top.height - foot.height) * TRUNK_BEND_SHARE;
    ModelPoint bend_offset = scale_point(make_random_offset(random_state), bend);
    bend_offset.height = 0;
    ModelPoint middle = scale_point(add_points(foot, top), 0.5f);
    ModelPoint control = add_points(middle, bend_offset);
    return (Curve){
        .start = foot,
        .control = control,
        .end = top,
    };
}


// `find_branch_end` returns the tip of a branch that starts at `start_height`, in the direction
// `angle` around the crown center. The tip lies on the crown shrunk to `BRANCH_REACH`, and a
// little above the start. Its slope mixes a random share with the branch start order
// `spread_share`, by the `rise_order_share` of `style`.
static ModelPoint find_branch_end(const Crown *crown, const TreeStyle *style, float angle,
                                  float start_height, float spread_share,
                                  uint32_t *random_state) {
    // With an ordered slope, the low branches reach the lower crown side and the high ones its
    // top, which rounds the crown bottom.
    float rise_random = next_random(random_state);
    float order_share = style->rise_order_share;
    float rise_share = rise_random * (1 - order_share) + spread_share * order_share;

    // In crown semi-axes, the tip offset has the length `reach * sqrtf(1 + rise * rise)`; this
    // `reach` keeps it at `BRANCH_REACH` for any slope.
    float rise = style->branch_lowest_rise + style->branch_rise_range * rise_share;
    float reach = BRANCH_REACH / sqrtf(1 + rise * rise);
    ModelPoint end = {
        .x = crown->center.x + cosf(angle) * crown->flat_radius * reach,
        .height = crown->center.height + rise * crown->half_height * reach,
        .y = crown->center.y + sinf(angle) * crown->flat_radius * reach,
    };

    // Lift tips that would sit too low; a branch would otherwise hang flat or downward.
    float lowest_end = start_height + BRANCH_MIN_CLIMB * crown->height;
    if (end.height < lowest_end)
        end.height = lowest_end;
    return end;
}


// `find_trunk_share` returns the curve parameter of the trunk point at `height`, from 0 at the
// foot to 1 at the top. The trunk height changes linearly along its curve (`make_trunk_curve`).
static float find_trunk_share(const Curve *trunk_curve, float height) {
    float trunk_span = trunk_curve->end.height - trunk_curve->start.height;
    return clamp_unit((height - trunk_curve->start.height) / trunk_span);
}


// `add_branch` adds branch `branch_index` of `branch_count`: a bark tube from the trunk out to
// the crown, arched upward, with leaf cards along its outer part. The
// branches start higher up the trunk as `branch_index` grows, and turn by the golden angle.
static void add_branch(TreeTemplate *tree, const Crown *crown, const TreeStyle *style,
                       const Curve *trunk_curve, float trunk_radius, int branch_index,
                       int branch_count, uint32_t *random_state) {
    // Branch start, on the part of the crown height that `style` sets for the branch starts.
    float spread_share = (branch_index + next_random(random_state)) / branch_count;
    float start_share = style->branch_start_low + style->branch_start_range * spread_share;
    float start_height = crown->bottom + crown->height * start_share;
    float trunk_share = find_trunk_share(trunk_curve, start_height);
    ModelPoint start = find_curve_point(trunk_curve, trunk_share);
    float angle = GOLDEN_ANGLE * branch_index + next_random(random_state);
    ModelPoint end = find_branch_end(crown, style, angle, start.height, spread_share,
                                     random_state);

    // Branch curve, arched up by lifting its middle control point.
    ModelPoint middle = scale_point(add_points(start, end), 0.5f);
    ModelPoint leg = subtract_points(end, start);
    middle.height += BRANCH_BOW * sqrtf(find_dot_product(leg, leg));
    Curve branch_curve = {
        .start = start,
        .control = middle,
        .end = end,
    };

    // Bark tube without a foot flare. The trunk radius at the branch start follows the same
    // linear taper as the trunk tube.
    float local_trunk_radius = trunk_radius * (1 - (1 - TRUNK_TOP_RADIUS_SHARE) * trunk_share);
    float start_radius = local_trunk_radius * BRANCH_RADIUS_SHARE;
    add_tube(tree, crown, &branch_curve, start_radius, start_radius * BRANCH_TIP_RADIUS_SHARE, 1,
             BRANCH_SIDES, BRANCH_SEGMENTS);

    // Leaf cards, anchored on the curve, one in each equal slice of the outer branch part.
    int leaf_count = style->leaves_per_branch;
    for (int leaf_index = 0; leaf_index < leaf_count; leaf_index++) {
        float leaf_share = (leaf_index + next_random(random_state)) / leaf_count;
        ModelPoint anchor = find_curve_point(&branch_curve, LEAF_START + LEAF_RANGE * leaf_share);
        add_leaf_card(tree, crown, anchor, random_state);
    }
}


// `add_leader_leaves` adds the leaf cards at the trunk top, anchored on the trunk curve from
// `LEADER_LEAF_START` to its end, one in each equal slice.
static void add_leader_leaves(TreeTemplate *tree, const Crown *crown, const Curve *trunk_curve,
                              int leaf_count, uint32_t *random_state) {
    for (int leaf_index = 0; leaf_index < leaf_count; leaf_index++) {
        float leaf_share = (leaf_index + next_random(random_state)) / leaf_count;
        float curve_share = LEADER_LEAF_START + LEADER_LEAF_RANGE * leaf_share;
        ModelPoint anchor = find_curve_point(trunk_curve, curve_share);
        add_leaf_card(tree, crown, anchor, random_state);
    }
}


// `make_stilt_root_curve` returns the curve of one stilt root, in the flat direction `angle` from
// the model's vertical axis. It runs from a random height on the trunk down to the ground, at a
// random distance from the trunk.
static Curve make_stilt_root_curve(const TreeSize *size, const Curve *trunk_curve, float angle,
                                   uint32_t *random_state) {
    // Root start, at a random height on the trunk.
    float start_random = next_random(random_state);
    float start_share = STILT_ROOT_LOWEST_START + STILT_ROOT_START_RANGE * start_random;
    float start_height = size->stilt_root_top * start_share;
    float trunk_share = find_trunk_share(trunk_curve, start_height);
    ModelPoint start = find_curve_point(trunk_curve, trunk_share);

    // Root end, at the trunk foot height of the game model.
    float reach_share = STILT_ROOT_MIN_REACH + STILT_ROOT_REACH_RANGE * next_random(random_state);
    float reach = size->stilt_root_spread * reach_share;
    ModelPoint end = {
        .x = cosf(angle) * reach,
        .height = size->trunk_bottom,
        .y = sinf(angle) * reach,
    };

    // The control point lies a little above the straight line from start to end, and moves
    // sideways at random, at right angles to `angle`. The root then bows outward and bends a
    // little to one side.
    float drop = start.height - end.height;
    float bend = STILT_ROOT_BEND_JITTER * reach * next_signed_random(random_state);
    float control_random = next_random(random_state);
    float control_drop = STILT_ROOT_MIN_CONTROL_DROP +
                         STILT_ROOT_CONTROL_DROP_RANGE * control_random;
    ModelPoint control = {
        .x = start.x + (end.x - start.x) * STILT_ROOT_KNEE - sinf(angle) * bend,
        .height = start.height - drop * control_drop,
        .y = start.y + (end.y - start.y) * STILT_ROOT_KNEE + cosf(angle) * bend,
    };
    return (Curve){
        .start = start,
        .control = control,
        .end = end,
    };
}


// `add_root_fork` adds the bark tube of a fork that leaves the stilt root `root_curve` near the
// ground. `angle` is the flat root direction and `root_start_radius` the root start radius. The fork
// turns at random from `angle`, and ends on the ground near the root end.
static void add_root_fork(TreeTemplate *tree, const TreeSize *size, const Crown *crown,
                          const Curve *root_curve, float angle, float root_start_radius,
                          uint32_t *random_state) {
    // Fork curve, with its control point halfway along it and a little below the fork start.
    float fork_share = STILT_FORK_MIN_SHARE + STILT_FORK_SHARE_RANGE * next_random(random_state);
    ModelPoint start = find_curve_point(root_curve, fork_share);
    float fork_angle = angle + STILT_FORK_TURN * next_signed_random(random_state);
    float root_reach = hypotf(root_curve->end.x, root_curve->end.y);
    float reach_share = STILT_FORK_MIN_REACH + STILT_FORK_REACH_RANGE * next_random(random_state);
    float reach = root_reach * reach_share;
    ModelPoint end = {
        .x = cosf(fork_angle) * reach,
        .height = size->trunk_bottom,
        .y = sinf(fork_angle) * reach,
    };
    ModelPoint control = scale_point(add_points(start, end), 0.5f);
    control.height = start.height - (start.height - end.height) * STILT_FORK_CONTROL_DROP;
    Curve fork_curve = {
        .start = start,
        .control = control,
        .end = end,
    };

    // The fork start radius follows the root radius where the fork leaves the root. Both radii
    // change linearly along their curve, as in `add_tube`.
    float local_radius = root_start_radius * (1 - (1 - STILT_ROOT_TIP_SHARE) * fork_share);
    float start_radius = local_radius * STILT_FORK_RADIUS_SHARE;
    add_tube(tree, crown, &fork_curve, start_radius, start_radius * STILT_ROOT_TIP_SHARE, 1,
             STILT_FORK_SIDES, STILT_FORK_SEGMENTS);
}


// `find_root_angle` returns the flat direction of root `root_index` of `root_count`. The roots
// are spread evenly around the trunk from `first_angle`, and each one turns at random by up to
// `STILT_ROOT_ANGLE_JITTER` of the root spacing, either way.
static float find_root_angle(float first_angle, int root_index, int root_count,
                             uint32_t *random_state) {
    float jitter = STILT_ROOT_ANGLE_JITTER * next_signed_random(random_state);
    return first_angle + FULL_TURN * (root_index + jitter) / root_count;
}


// `add_stilt_roots` adds the bark tubes of the stilt roots and their forks. The roots are spread
// evenly around the trunk from a random first direction, and each one turns a little at random.
static void add_stilt_roots(TreeTemplate *tree, const TreeSize *size, const Crown *crown,
                            const Curve *trunk_curve, float trunk_radius,
                            uint32_t *random_state) {
    int root_count = STILT_ROOT_MIN_COUNT +
                     (int)(next_random(random_state) * STILT_ROOT_EXTRA_COUNT);
    float first_angle = FULL_TURN * next_random(random_state);
    float start_radius = trunk_radius * STILT_ROOT_RADIUS_SHARE;
    float end_radius = start_radius * STILT_ROOT_TIP_SHARE;
    for (int root_index = 0; root_index < root_count; root_index++) {
        float angle = find_root_angle(first_angle, root_index, root_count, random_state);
        Curve root_curve = make_stilt_root_curve(size, trunk_curve, angle, random_state);
        add_tube(tree, crown, &root_curve, start_radius, end_radius, 1, STILT_ROOT_SIDES,
                 STILT_ROOT_SEGMENTS);
        if (next_random(random_state) < STILT_FORK_CHANCE)
            add_root_fork(tree, size, crown, &root_curve, angle, start_radius, random_state);
    }
}


// `make_base_root_curve` returns the curve of one base root, in the flat direction `angle` from
// the model's vertical axis. It runs from inside the trunk foot (radius `trunk_radius`) down to
// the ground, at a random distance from the trunk.
static Curve make_base_root_curve(const TreeSize *size, const Curve *trunk_curve,
                                  float trunk_radius, float angle, uint32_t *random_state) {
    // Root start at the trunk foot height, and root end on the ground.
    ModelPoint foot = trunk_curve->start;
    float start_offset = trunk_radius * BASE_ROOT_START_SHARE;
    ModelPoint start = {
        .x = foot.x + cosf(angle) * start_offset,
        .height = foot.height,
        .y = foot.y + sinf(angle) * start_offset,
    };
    float reach_share = BASE_ROOT_MIN_REACH + BASE_ROOT_REACH_RANGE * next_random(random_state);
    float reach = size->stilt_root_spread * reach_share;
    ModelPoint end = {
        .x = cosf(angle) * reach,
        .height = size->trunk_bottom,
        .y = sinf(angle) * reach,
    };

    // The control point lies close to the start in flat distance, but half the root drop lower.
    // The root then drops steeply from the trunk foot first, and spreads out near the ground.
    float drop = start.height - end.height;
    ModelPoint control = {
        .x = start.x + (end.x - start.x) * BASE_ROOT_SPREAD_SHARE,
        .height = start.height - drop * BASE_ROOT_DROP_SHARE,
        .y = start.y + (end.y - start.y) * BASE_ROOT_SPREAD_SHARE,
    };
    return (Curve){
        .start = start,
        .control = control,
        .end = end,
    };
}


// `add_base_roots` adds the bark tubes of the base roots, which leave the trunk foot. As in
// `add_stilt_roots`, they are spread evenly around the trunk, and each one turns a little.
static void add_base_roots(TreeTemplate *tree, const TreeSize *size, const Crown *crown,
                           const Curve *trunk_curve, float trunk_radius, uint32_t *random_state) {
    int root_count = BASE_ROOT_MIN_COUNT +
                     (int)(next_random(random_state) * BASE_ROOT_EXTRA_COUNT);
    float first_angle = FULL_TURN * next_random(random_state);
    float start_radius = trunk_radius * STILT_ROOT_RADIUS_SHARE;
    float end_radius = start_radius * STILT_ROOT_TIP_SHARE;
    for (int root_index = 0; root_index < root_count; root_index++) {
        float angle = find_root_angle(first_angle, root_index, root_count, random_state);
        Curve root_curve = make_base_root_curve(size, trunk_curve, trunk_radius, angle,
                                                random_state);
        add_tube(tree, crown, &root_curve, start_radius, end_radius, 1, STILT_ROOT_SIDES,
                 STILT_ROOT_SEGMENTS);
    }
}


// `find_template_bounds` finds the largest flat distance of the tree vertices from the model's
// vertical axis, and their lowest and highest heights. trees.c builds the visibility box of each
// placed tree from them.
static void find_template_bounds(TreeTemplate *tree) {
    tree->flat_radius = 0;
    tree->lowest_height = INFINITY;
    tree->highest_height = -INFINITY;

    // Both vertex lists, bark first.
    const TreeVertex *vertex_lists[] = {tree->bark_vertices, tree->leaf_vertices};
    const int vertex_counts[] = {tree->bark_vertex_count, tree->leaf_vertex_count};
    int list_count = (int)(sizeof vertex_counts / sizeof vertex_counts[0]);
    for (int list_index = 0; list_index < list_count; list_index++) {
        for (int vertex_index = 0; vertex_index < vertex_counts[list_index]; vertex_index++) {
            ModelPoint position = vertex_lists[list_index][vertex_index].position;
            float flat_distance = hypotf(position.x, position.y);
            tree->flat_radius = fmaxf(tree->flat_radius, flat_distance);
            tree->lowest_height = fminf(tree->lowest_height, position.height);
            tree->highest_height = fmaxf(tree->highest_height, position.height);
        }
    }
}


// `build_tree_template` builds the bark and leaf quads of one tree in `tree`, for the game model
// size `size`. The same `seed` always gives the same tree.
void build_tree_template(const TreeSize *size, uint32_t seed, TreeTemplate *tree) {
    // `| 1` keeps the xorshift state nonzero; a zero state would stay zero and give the same
    // number forever.
    uint32_t random_state = hash_cell((int32_t)seed, 0, TEMPLATE_SALT) | 1;
    tree->bark_vertex_count = 0;
    tree->leaf_vertex_count = 0;

    // The game models with stilt roots are mangroves; the others are broadleaf trees.
    bool has_stilt_roots = size->stilt_root_top > 0;
    const TreeStyle *style = has_stilt_roots ? &MANGROVE_STYLE : &BROADLEAF_STYLE;
    Crown crown = make_crown(size, style);

    // Trunk, with its foot radius scaled to the whole tree height.
    // With stilt roots, the trunk foot lies above the ground, without a flare, and
    // `add_rounded_base` closes it. The stilt and base roots alone reach the ground.
    float stilt_foot_height = size->stilt_root_top * STILT_TRUNK_FOOT_SHARE;
    float foot_height = has_stilt_roots ? stilt_foot_height : size->trunk_bottom;
    Curve trunk_curve = make_trunk_curve(foot_height, &crown, &random_state);
    float tree_height = size->crown_top - size->trunk_bottom;
    float trunk_radius = tree_height * style->trunk_radius_share;
    add_tube(tree, &crown, &trunk_curve, trunk_radius, trunk_radius * TRUNK_TOP_RADIUS_SHARE,
             style->foot_flare, TRUNK_SIDES, TRUNK_SEGMENTS);
    if (has_stilt_roots) {
        add_rounded_base(tree, &crown, &trunk_curve, trunk_radius, TRUNK_SIDES);
        add_stilt_roots(tree, size, &crown, &trunk_curve, trunk_radius, &random_state);
        add_base_roots(tree, size, &crown, &trunk_curve, trunk_radius, &random_state);
    }

    // Branches with their leaves, then the trunk top leaves.
    float extra_branch_random = next_random(&random_state);
    int branch_count = style->min_branch_count +
                       (int)(extra_branch_random * style->extra_branch_count);
    for (int branch_index = 0; branch_index < branch_count; branch_index++)
        add_branch(tree, &crown, style, &trunk_curve, trunk_radius, branch_index, branch_count,
                   &random_state);
    add_leader_leaves(tree, &crown, &trunk_curve, style->leader_leaf_count, &random_state);

    // Bark shade of the style, then the bounds of all vertices.
    for (int vertex_index = 0; vertex_index < tree->bark_vertex_count; vertex_index++)
        tree->bark_vertices[vertex_index].shade *= style->bark_shade;
    find_template_bounds(tree);
}
