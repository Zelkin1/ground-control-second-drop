// This header gives every area the geometry of 2D line segments: the closest point of a segment
// to a point, the distance from a point to a segment, the crossing test of two segments, the
// length of a polyline, and the count of equal steps along a length.
#pragma once

#include <algorithm>
#include <cmath>
#include <iterator>
#include <span>

#include "vector.h"

namespace segment {

// `segment::getClosestPoint` returns the point of the segment from `start` to `end` closest to
// `point`: the projection of `point` on the segment line, clamped to the segment ends.
inline V2 getClosestPoint(V2 point, V2 start, V2 end) {
    V2 along = vecSub(end, start);
    float length2 = vecLenSquared(along);

    // A segment of zero length has a single point; the projection would divide by 0.
    if (length2 <= 0.0f)
        return start;

    V2 toPoint = vecSub(point, start);
    float fraction = std::clamp(vecDot(toPoint, along) / length2, 0.0f, 1.0f);
    V2 closest = vecAdd(start, vecMult(along, fraction));
    return closest;
}


// `segment::measureDistance` returns the distance from `point` to the segment from `start` to
// `end`.
inline float measureDistance(V2 point, V2 start, V2 end) {
    V2 closest = getClosestPoint(point, start, end);
    float distance = vecLen(vecSub(point, closest));
    return distance;
}


// `segment::doCross` returns whether the ends of each segment lie strictly on opposite sides of
// the other segment. Segments that only touch, or that lie on one line, do not cross.
inline bool doCross(V2 aStart, V2 aEnd, V2 bStart, V2 bEnd) {
    V2 aAlong = vecSub(aEnd, aStart);
    V2 bAlong = vecSub(bEnd, bStart);

    float bStartSide = vecCross(aAlong, vecSub(bStart, aStart));
    float bEndSide = vecCross(aAlong, vecSub(bEnd, aStart));
    float aStartSide = vecCross(bAlong, vecSub(aStart, bStart));
    float aEndSide = vecCross(bAlong, vecSub(aEnd, bStart));

    bool areCrossing = bStartSide * bEndSide < 0.0f && aStartSide * aEndSide < 0.0f;
    return areCrossing;
}


// `segment::measureTotalLength` returns the length of the polyline through `points`.
inline float measureTotalLength(std::span<const V2> points) {
    float length = 0.0f;
    for (int i = 1; i < std::ssize(points); i++) {
        length += vecLen(vecSub(points[i], points[i - 1]));
    }
    return length;
}


// `segment::countSpacings` returns how many steps of `spacing` fit best into `length`, rounded to
// the nearest count and at least 1.
inline int countSpacings(float length, float spacing) {
    int count = static_cast<int>(std::round(length / spacing));
    if (count < 1)
        return 1;
    return count;
}

}
