// This header defines the 2D vector type `V2` with its arithmetic functions, and inline helpers
// for directions and for conversions between map vectors and the reference frame of a facing
// direction. The directions assume x to the right and y up.
#pragma once

#include <cmath>

// 2D point or vector, such as a map position in meters.
struct V2 {
    float x;
    float y;
};

inline bool operator==(V2 a, V2 b) {
    return a.x == b.x && a.y == b.y;
}


// These functions do vector arithmetic. `vecMult` scales a vector by a number. `vecCross` is the
// 2D cross product: positive when `b` points to the left of `a`, with x to the right and y up.
inline V2 vecAdd(V2 a, V2 b) {
    return {
        .x = a.x + b.x,
        .y = a.y + b.y,
    };
}


inline V2 vecSub(V2 a, V2 b) {
    return {
        .x = a.x - b.x,
        .y = a.y - b.y,
    };
}


inline V2 vecMult(V2 a, float factor) {
    return {
        .x = a.x * factor,
        .y = a.y * factor,
    };
}


inline float vecDot(V2 a, V2 b) {
    return a.x * b.x + a.y * b.y;
}


inline float vecCross(V2 a, V2 b) {
    return a.x * b.y - a.y * b.x;
}


inline float vecLenSquared(V2 a) {
    return vecDot(a, a);
}


inline float vecLen(V2 a) {
    return std::sqrt(vecLenSquared(a));
}


// `vecTurnRight` returns the direction 90 degrees clockwise from `forward`, with x to the right
// and y up: it points to the right as seen when facing along `forward`.
inline V2 vecTurnRight(V2 forward) {
    return {
        .x = forward.y,
        .y = -forward.x,
    };
}


// `vecNormalize` returns `vector` scaled to length 1, or `fallback` when the squared length of
// `vector` is at most `minLength2`, too short for a stable direction.
inline V2 vecNormalize(V2 vector, float minLength2, V2 fallback) {
    float length2 = vecLenSquared(vector);
    if (length2 <= minLength2)
        return fallback;

    V2 direction = vecMult(vector, 1.0f / std::sqrt(length2));
    return direction;
}


// `vecToFacingFrame` converts a map vector into the reference frame of `forward`: x is the part to
// the right, y the part ahead. `forward` must have length 1. `vecToMap` converts back.
inline V2 vecToFacingFrame(V2 vector, V2 forward) {
    V2 right = vecTurnRight(forward);
    float rightPart = vecDot(vector, right);
    float aheadPart = vecDot(vector, forward);

    return {
        .x = rightPart,
        .y = aheadPart,
    };
}


inline V2 vecToMap(V2 offset, V2 forward) {
    V2 sideways = vecMult(vecTurnRight(forward), offset.x);
    V2 along = vecMult(forward, offset.y);
    V2 mapOffset = vecAdd(sideways, along);
    return mapOffset;
}
