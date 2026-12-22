// This file draws dotted rings on the ground with the game's order marker: the landing ring and
// the dropship range rings of the dropship call, and the force-fire range rings. Rings larger than
// the 30 m landing ring get more segments, at the same dot spacing, and turn slower, at the same
// edge speed.
//
// The gc.exe addresses are in the gc_*.h headers (mod/game/), and the byte sizes and offsets of
// the marker and its ring shape are below (docs/game/interface.md, section 'Order preview and
// markers').

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "gc_markers.h"
#include "gc_application.h"
#include "gc_drawing.h"
#include "gc_interface.h"
#include "vector.h"

using namespace std;

namespace {

// Order marker of the game, and the line half width of the mod rings.
constexpr int markerByteSize = 0x34;
constexpr int markerShape = 0x4;                    // pointer to the ring shape
constexpr int ringShapeNumber = 0;                  // picks the shared ring shape
constexpr float outlineRadiusM = 1.0f;              // radius of an outline marker
constexpr float markerLineHalfWidthM = 0.5f;        // TODO: confirm the source
// Ring shape of the game: points on the unit circle, and segments that each join two points.
constexpr int shapeByteSize = 0x10;
constexpr int shapePoints = 0x0;                // pointer to x, y float pairs
constexpr int shapePointCount = 0x4;            // byte
constexpr int shapeSegments = 0x8;              // pointer to pairs of point index bytes
constexpr int shapeSegmentCount = 0xc;          // byte
constexpr int gameRingSegmentCount = 12;        // segments of the shared ring shape
constexpr int maxRingSegments = 255;            // largest count that a byte holds
// Reference ring: the 30 m landing ring of the dropship call, with the shared ring shape.
constexpr float referenceRingRadiusM = 30.0f;
constexpr float referenceTurnRadPerSec = pi;        // turn rate of the game's order markers
constexpr float ringEdgeSpeedMPerSec = referenceTurnRadPerSec * referenceRingRadiusM;

using MarkerConstructFunction = void *(__thiscall *)(void *marker,
                                                     const float *position,
                                                     float radiusM,
                                                     float fadeSec,
                                                     float turnRadPerSec,
                                                     float lineHalfWidthM,
                                                     int isFading,
                                                     int shapeNumber);
using MarkerSetTextureFunction = void(__thiscall *)(void *marker, void *texture);
using MarkerSetPositionFunction = void(__thiscall *)(void *marker, const float *position);
using MarkerDrawFunction = bool(__thiscall *)(void *marker);

// The shape points are x, y pairs of floats, read and written as `V2`.
static_assert(sizeof(V2) == 2 * sizeof(float));


// `buildRingShape` creates a never-freed ring shape on the game heap, so that a ring of `radiusM`
// has the dot spacing of the 12-point 30 m ring: 12 to 255 unit-circle points in a closed loop.
void *buildRingShape(float radiusM) {
    float scaledCount = gameRingSegmentCount * radiusM / referenceRingRadiusM;
    int roundedCount = lround(scaledCount);
    int count = clamp(roundedCount, gameRingSegmentCount, maxRingSegments);

    void *shape = gc::allocateMemory(shapeByteSize);
    int pointsByteSize = count * static_cast<int>(sizeof(V2));
    auto Points = static_cast<V2 *>(gc::allocateMemory(pointsByteSize));
    auto segments = static_cast<uint8_t *>(gc::allocateMemory(count * 2));
    for (int i = 0; i < count; i++) {
        float angle = 2 * pi * i / count;

        Points[i] = V2{
            .x = sin(angle),
            .y = cos(angle),
        };

        int startIndex = 2 * i;
        segments[startIndex] = static_cast<uint8_t>(i);
        segments[startIndex + 1] = static_cast<uint8_t>((i + 1) % count);
    }
    gc::writePointer(shape, shapePoints, Points);
    gc::writeByte(shape, shapePointCount, count);
    gc::writePointer(shape, shapeSegments, segments);
    gc::writeByte(shape, shapeSegmentCount, count);
    return shape;
}


// `buildMarker` creates a ring marker of `radiusM` and `turnRadPerSec` on the game heap, with
// the game marker constructor and `ownShape` as its ring shape.
void *buildMarker(void *ownShape, float radiusM, float turnRadPerSec) {
    void *marker = gc::allocateMemory(markerByteSize);
    auto markerConstructor = reinterpret_cast<MarkerConstructFunction>(gc::markerConstructAddress);

    // The constructor reads only the shared shape pointer, which the game's markers read too.
    void **shapeSlot = reinterpret_cast<void **>(gc::ringShapePointerAddress);
    void *sharedShape = *shapeSlot;
    *shapeSlot = ownShape;
    markerConstructor(marker, nullptr, radiusM, 0.0f, turnRadPerSec, markerLineHalfWidthM, 0,
                      ringShapeNumber);
    *shapeSlot = sharedShape;
    return marker;
}

}        // --------------------- END namespace ---------------------


// `gc::loadGameTexture` calls the game texture loader with the flags of the game's own marker
// textures. TODO: confirm the meaning of the loader flags.
void *gc::loadGameTexture(const char *fileName) {
    void *texture = gc::loadTexture(fileName, 0, 1, 0, 0, 0);
    return texture;
}


// `gc::buildGroundRing` builds an order marker of `radiusM` on a ring shape of its own.
void *gc::buildGroundRing(float radiusM) {
    // Larger rings turn slower, so that their edges move at the edge speed of the 30 m ring.
    float turnRadPerSec = ringEdgeSpeedMPerSec / radiusM;

    // The interface setup (0x4ab890) frees the shared ring shape that stored rings would read.
    void *ownShape = buildRingShape(radiusM);
    void *ring = buildMarker(ownShape, radiusM, turnRadPerSec);
    return ring;
}


// `gc::buildGroundOutline` builds a marker that never turns, on a ring shape of its own, with the
// radius 1, so that the shape points are the map offsets of the outline from its position.
void *gc::buildGroundOutline(float radiusM) {
    void *ownShape = buildRingShape(radiusM);
    void *outline = buildMarker(ownShape, outlineRadiusM, 0.0f);
    return outline;
}


// `gc::getGroundOutlinePoints` reads the point array and the point count of the shape of the
// outline marker `outline`.
span<V2> gc::getGroundOutlinePoints(void *outline) {
    void *shape = gc::readPointer(outline, markerShape);
    auto Points = static_cast<V2 *>(gc::readPointer(shape, shapePoints));
    span<V2> OutlinePoints(Points, gc::readByte(shape, shapePointCount));
    return OutlinePoints;
}


// `gc::drawGroundRing` sets the texture and the position of `ring` with the game marker setters,
// and draws it with the game marker draw.
void gc::drawGroundRing(void *ring, float x, float y, void *texture) {
    reinterpret_cast<MarkerSetTextureFunction>(gc::markerSetTextureAddress)(ring, texture);
    float position[2] = {x, y};
    reinterpret_cast<MarkerSetPositionFunction>(gc::markerSetPositionAddress)(ring, position);
    reinterpret_cast<MarkerDrawFunction>(gc::markerDrawAddress)(ring);
}
