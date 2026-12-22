// This header exposes the squad routes to the other pathfinding files: their lookup and shortening
// (route.cpp), and their smoothing (smoothing.cpp). Route distances are measured along the route
// from its first point, in meters.
#pragma once

#include <span>
#include <tuple>

#include "sim.h"

namespace route {

constexpr float epsilonM = 1e-3f;                // shorter route segments count as zero length
constexpr float freeDistanceStepM = 0.5f;        // probe step of `route::measureFreeDistance()`

// `route::getPoint` returns the route point at route `distance` and the unit direction of the
// route segment there. Distances outside the route are clamped to its ends.
std::tuple<V2, V2> getPoint(const sim::Squad_ &Squad, float distance);

// `route::getExtendedPoint` returns the route point at route `distance`; beyond both ends, the
// route continues in a straight line.
V2 getExtendedPoint(const sim::Squad_ &Squad, float distance);

// `route::getFormationDirection` returns the formation forward direction at route `distance`, the
// chord over a few meters around it, and the route point there.
std::tuple<V2, V2> getFormationDirection(const sim::Squad_ &Squad, float distance);

// `route::measureFreeDistance` returns the distance from `point` along the unit vector `direction`
// to the first cell that `terrainClass` cannot pass, or `maxDistance` when there is none.
float measureFreeDistance(V2 point, V2 direction, int terrainClass, float maxDistance);

// `route::moveStart` moves the route start behind `center` by the mean parking offset, to center
// the formation, else to `center`. If neither point can start the route, the start is not moved.
void moveStart(sim::Squad_ &Squad,
               std::span<const float> parkingPos,
               V2 facing,
               V2 center,
               int terrainClass);

// `route::shorten` drops route points that a clear band of half width `maxRadius` skips, then
// slides each corner along the next segment while a wider band from the preceding point is clear.
void shorten(sim::Squad_ &Squad, float maxRadius, int terrainClass);

// `route::takeShorterCentered` searches a route from `center`, not the front member, and takes it
// when clearly shorter than the current route. `cornerGap` goes to the game path search.
void takeShorterCentered(sim::Squad_ &Squad,
                         std::span<const float> parkingPos,
                         V2 facing,
                         V2 center,
                         float maxRadius,
                         int terrainClass,
                         float cornerGap);

// `route::addLeadInPoints` inserts a turning arc of `turnRadius` after the route start, so that a
// squad moving along `direction` turns smoothly. A blocked arc, or one with no room, is not added.
void addLeadInPoints(sim::Squad_ &Squad,
                     V2 direction,
                     float turnRadius,
                     float maxRadius,
                     int terrainClass);

// `route::smooth` replaces the squad route with a smooth curve, unless it lacks body clearance or
// has a hairpin bend. `fullSpeedMinRadius` is the members' smallest turn radius at top speed.
void smooth(sim::Squad_ &Squad,
            float maxRadius,
            float halfWidth,        // half width of the formation
            float fullSpeedMinRadius,
            int terrainClass);

// `route::tryStartAt` replaces the first route point with `point` when `terrainClass` can pass
// it and the line to the second route point is clear. Returns true when the start was moved.
bool tryStartAt(sim::Squad_ &Squad, V2 point, int terrainClass);

// `route::isBandClear` returns whether `terrainClass` can pass a band of `halfWidth` around the
// segment from `from` to `to`, testing only the center line and the two edges, not between them.
bool isBandClear(V2 from, V2 to, float halfWidth, int terrainClass);

}
