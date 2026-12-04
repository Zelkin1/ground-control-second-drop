// This file draws dotted rings on the ground with the game's order marker: the landing ring and
// the dropship range rings of the dropship call, and the force-fire range rings. Rings larger than
// the reference ring get more segments, at the same dot spacing, and turn slower, at the same
// edge speed.
//
// Addresses are code and data addresses in gc.exe, and the other numbers below are byte offsets
// in game objects.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "mod.h"
#include "game_entity.h"
#include "sim.h"

// Order marker: its byte size, its constructor, the functions that set its texture and map
// position, and its draw function (TODO: confirm the source of the line half width).
#define MARKER_SIZE 0x34
#define MARKER_CONSTRUCT_ADDRESS 0x4c73d0
#define MARKER_SET_TEXTURE_ADDRESS 0x4c35b0
#define MARKER_SET_POSITION_ADDRESS 0x4c3600
#define MARKER_DRAW_ADDRESS 0x4c7470
#define MARKER_LINE_HALF_WIDTH_METERS 0.5f
// With shape number 0, the constructor reads the shared ring shape that the pointer at
// `RING_SHAPE_POINTER_ADDRESS` gives, the game's 12-point ring. A shape holds a pointer to its
// points (x, y pairs on the unit circle), the point count byte, a pointer to its segments (pairs
// of point index bytes), and the segment count byte. Byte indexes and counts limit a ring to
// `MAX_RING_SEGMENTS`.
#define MARKER_RING_SHAPE 0
#define MARKER_SHAPE 4
#define OUTLINE_SCALE 1.0f
#define RING_SHAPE_POINTER_ADDRESS 0x6e7770
#define SHAPE_SIZE 0x10
#define SHAPE_POINTS 0x0
#define SHAPE_POINT_COUNT 4
#define SHAPE_SEGMENTS 8
#define SHAPE_SEGMENT_COUNT 0xc
#define GAME_RING_SEGMENT_COUNT 12
#define MAX_RING_SEGMENTS 255
// The reference ring is the 30 m landing ring of the dropship call, drawn with the game's
// 12-point ring and the turn rate of its order markers, in radians per second.
#define REFERENCE_RING_RADIUS_METERS 30.0f
#define REFERENCE_TURN_RATE 3.14159265f
#define RING_EDGE_SPEED_METERS_PER_SECOND (REFERENCE_TURN_RATE * REFERENCE_RING_RADIUS_METERS)
// Game texture loader. It returns an already loaded texture of the same name, and loads the file
// only when no such texture is loaded.
#define LOAD_TEXTURE_ADDRESS 0x42b8b0

typedef void *(THISCALL *MarkerConstructFunction)(void *marker, const float *position,
                                                  float radius, float fade_seconds,
                                                  float turn_rate, float line_half_width,
                                                  int is_fading, int shape_number);
typedef void(THISCALL *MarkerSetTextureFunction)(void *marker, void *texture);
typedef void(THISCALL *MarkerSetPositionFunction)(void *marker, const float *position);
typedef bool(THISCALL *MarkerDrawFunction)(void *marker);
typedef void *(*LoadTextureFunction)(const GameString *file_name, int argument_2, int argument_3,
                                     int argument_4, int argument_5, int argument_6);


void *load_game_texture(const char *file_name) {
    GameString name;
    make_game_string(&name, file_name);
    LoadTextureFunction load = (LoadTextureFunction)LOAD_TEXTURE_ADDRESS;
    // TODO: confirm the meaning of the loader arguments after the name.
    void *texture = load(&name, 0, 1, 0, 0, 0);
    free_game_string(&name);
    return texture;
}


// `count_ring_segments` returns the segment count of a ring of `radius_meters`, with segments as
// long as those of the reference ring, which keeps its dot spacing. A ring never has fewer
// segments than the game ring, nor more than `MAX_RING_SEGMENTS`.
static int count_ring_segments(float radius_meters) {
    float segment_count = GAME_RING_SEGMENT_COUNT * radius_meters / REFERENCE_RING_RADIUS_METERS;
    int rounded_count = (int)(segment_count + 0.5f);
    if (rounded_count < GAME_RING_SEGMENT_COUNT)
        return GAME_RING_SEGMENT_COUNT;
    return rounded_count > MAX_RING_SEGMENTS ? MAX_RING_SEGMENTS : rounded_count;
}


// `build_ring_shape` creates a ring shape on the game heap, in the layout of the game ring
// shape: `segment_count` points spread evenly on the unit circle, each joined to the next. The
// shape is never freed.
static void *build_ring_shape(int segment_count) {
    // `points` holds an x, y pair per point, and `segments` a pair of point indexes per segment.
    // Angles grow from +y toward +x, and each point lies at (sin, cos) of its angle.
    GameNewFunction game_new = (GameNewFunction)GAME_NEW_ADDRESS;
    void *shape = game_new(SHAPE_SIZE);
    float *points = game_new((unsigned)segment_count * 2 * sizeof(float));
    uint8_t *segments = game_new((unsigned)segment_count * 2);
    for (int point_index = 0; point_index < segment_count; point_index++) {
        float angle = 2 * PI * (float)point_index / (float)segment_count;
        points[2 * point_index] = sinf(angle);
        points[2 * point_index + 1] = cosf(angle);
        segments[2 * point_index] = (uint8_t)point_index;
        segments[2 * point_index + 1] = (uint8_t)((point_index + 1) % segment_count);
    }
    write_pointer(shape, SHAPE_POINTS, points);
    write_byte(shape, SHAPE_POINT_COUNT, (uint8_t)segment_count);
    write_pointer(shape, SHAPE_SEGMENTS, segments);
    write_byte(shape, SHAPE_SEGMENT_COUNT, (uint8_t)segment_count);
    return shape;
}


// `build_marker` creates a ring marker of `radius_meters` and `turn_rate` on the game heap, with
// the game marker constructor and `own_shape` as its ring shape.
static void *build_marker(void *own_shape, float radius_meters, float turn_rate) {
    void *marker = ((GameNewFunction)GAME_NEW_ADDRESS)(MARKER_SIZE);
    MarkerConstructFunction construct = (MarkerConstructFunction)MARKER_CONSTRUCT_ADDRESS;

    // The constructor takes the shared ring shape, keeps a pointer to it, and sizes the marker
    // point and line arrays from it. `own_shape` stays in the shared pointer only during the
    // call. Otherwise, the order markers that the game builds later would get that shape.
    void **shape_slot = (void **)RING_SHAPE_POINTER_ADDRESS;
    void *game_shape = *shape_slot;
    *shape_slot = own_shape;
    construct(marker, NULL, radius_meters, 0, turn_rate, MARKER_LINE_HALF_WIDTH_METERS, false,
              MARKER_RING_SHAPE);
    *shape_slot = game_shape;
    return marker;
}


void *build_ground_ring(float radius_meters) {
    // Every ring edge moves at the reference ring edge speed; larger rings turn slower.
    float turn_rate = RING_EDGE_SPEED_METERS_PER_SECOND / radius_meters;
    // Each ring gets its own shape, also one with the game segment count. The game interface
    // setup (0x4ab890), which runs at each mission start, frees the shared ring shape and builds
    // a new one (0x4c3260). A ring that kept the game shape would read freed memory in a later
    // mission.
    void *own_shape = build_ring_shape(count_ring_segments(radius_meters));
    return build_marker(own_shape, radius_meters, turn_rate);
}


void *build_ground_outline(float radius_meters) {
    // WHY: an outline keeps the angle 0 and the scale 1, so its shape points are the map
    // offsets of its corners from the position, which `set_ground_outline_point` writes.
    void *own_shape = build_ring_shape(count_ring_segments(radius_meters));
    return build_marker(own_shape, OUTLINE_SCALE, 0);
}


int get_ground_outline_point_count(const void *outline) {
    return read_byte(read_pointer(outline, MARKER_SHAPE), SHAPE_POINT_COUNT);
}


void set_ground_outline_point(void *outline, int point_index, float x_offset, float y_offset) {
    float *points = read_pointer(read_pointer(outline, MARKER_SHAPE), SHAPE_POINTS);
    points[2 * point_index] = x_offset;
    points[2 * point_index + 1] = y_offset;
}


void draw_ground_ring(void *ring, float x, float y, void *texture) {
    ((MarkerSetTextureFunction)MARKER_SET_TEXTURE_ADDRESS)(ring, texture);
    float position[2] = {x, y};
    ((MarkerSetPositionFunction)MARKER_SET_POSITION_ADDRESS)(ring, position);
    ((MarkerDrawFunction)MARKER_DRAW_ADDRESS)(ring);
}
