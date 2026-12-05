// This header defines the 2D vector type `V2` and inline helpers for vector arithmetic, for
// directions, and for conversions between map vectors and the frame of a facing direction. The
// directions assume x to the right and y up.
#ifndef VECTOR_H
#define VECTOR_H

#include <math.h>

#define PI 3.14159265f

// Point or vector in map coordinates, in meters.
typedef struct {
    float x;
    float y;
} V2;

// `v2` builds a vector from its two components.
static inline V2 v2(float x, float y) {
    return (V2){
        .x = x,
        .y = y,
    };
}


// These helpers do vector arithmetic. `det2` is the 2D cross product: positive when `b` points to
// the left of `a`, with x to the right and y up.
static inline V2 add(V2 a, V2 b) {
    return v2(a.x + b.x, a.y + b.y);
}
static inline V2 sub(V2 a, V2 b) {
    return v2(a.x - b.x, a.y - b.y);
}
static inline V2 mul(V2 a, float factor) {
    return v2(a.x * factor, a.y * factor);
}
static inline float dot(V2 a, V2 b) {
    return a.x * b.x + a.y * b.y;
}
static inline float det2(V2 a, V2 b) {
    return a.x * b.y - a.y * b.x;
}
static inline float length_squared(V2 a) {
    return dot(a, a);
}
static inline float len(V2 a) {
    return sqrtf(length_squared(a));
}


// `get_right` returns the direction 90 degrees clockwise from `forward`. With x to the right and
// y up, it points to the right of a unit facing along `forward`.
static inline V2 get_right(V2 forward) {
    return v2(forward.y, -forward.x);
}


// `get_direction` returns `vector` scaled to length 1, or `fallback` when `vector` is too short
// for a stable direction.
static inline V2 get_direction(V2 vector, float min_length_squared, V2 fallback) {
    if (length_squared(vector) > min_length_squared)
        return mul(vector, 1 / len(vector));
    return fallback;
}


// `get_frame_offset` converts a map vector into the frame of `forward`: x is the part to the
// right, y the part ahead. `forward` must have length 1. `get_map_offset` converts back.
static inline V2 get_frame_offset(V2 vector, V2 forward) {
    V2 right = get_right(forward);
    return v2(dot(vector, right), dot(vector, forward));
}


static inline V2 get_map_offset(V2 offset, V2 forward) {
    V2 sideways = mul(get_right(forward), offset.x);
    V2 along = mul(forward, offset.y);
    return add(sideways, along);
}


// `clamp_float` limits `value` to the range from `low` to `high`.
static inline float clamp_float(float value, float low, float high) {
    if (value < low)
        return low;
    return value > high ? high : value;
}

#endif
