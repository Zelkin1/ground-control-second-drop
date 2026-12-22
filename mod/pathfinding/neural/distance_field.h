// This header exposes the distance fields of the neural pathing (distance_field.cpp) to the
// network inputs, the neural driving, and builds outside mod/. The fields have their own header
// because they are not part of the network API in neural.h.
#pragma once

#include "sim.h"

namespace neural {

// Travel costs to a squad's destination from cells within 60 m of its route, higher near walls.
struct DistanceField_;

constexpr float unreachedM = 1e9f;        // `neural::getRemainingM` result far from the field

// `neural::computeSquadField` replaces the distance field of `Squad`. It returns false, and leaves
// the squad without one, for no route, no memory, or a destination blocked or far from the route.
[[nodiscard]] bool computeSquadField(const sim::Squad_ &Squad);

// `neural::findSquadField` returns the distance field of `Squad`, or `nullptr` when it has none.
const DistanceField_ *findSquadField(const sim::Squad_ &Squad);

// `neural::forgetDistanceFields` invalidates all distance fields and the cached wall costs that
// they are computed from. Call it when a new map or scenario starts.
void forgetDistanceFields();

// `neural::cacheAddedCosts` returns the added wall cost of each grid cell for `terrainClass`, or
// `nullptr`. Call it before threads compute fields at the same time, so that only one fills it.
const uint8_t *cacheAddedCosts(int terrainClass);

// `neural::getRemainingM` returns the travel cost in meters from `point` to the destination.
// Outside the field, it goes through the best field cell within 8 cells, or returns `unreachedM`.
float getRemainingM(const DistanceField_ &Field, V2 point);

// `neural::followDistanceField` walks from `point` to ever cheaper cells, for `lengthM` or to the
// destination cell, and returns the final cell center, or `point` when no field cell is near.
V2 followDistanceField(const DistanceField_ &Field, V2 point, float lengthM);

}
