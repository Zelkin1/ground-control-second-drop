// This header declares the tuning values that several pathfinding folders read: the limits and
// tolerances below, and the driving parameters of each faction (tuning.cpp). A value that only one
// folder reads stays in that folder.
#pragma once

#include "sim.h"

namespace tuning {

constexpr float speedTimeConstantSec = 0.1f;         // time to reach a target speed
constexpr float largeValue = 1e9f;                   // start value for minimum searches
constexpr float noLimit = 1e9f;                      // speed cap value that limits nothing
constexpr float lengthSquaredEpsilon = 1e-6f;        // no direction below this squared length
constexpr float minFreeProbeM = 30.0f;               // smallest sideways free-space probe length
constexpr float laneMarginM = 1.5f;        // gap kept between outer lanes and blocked cells

// Driving parameters that can differ by faction, returned by `tuning::getForType()`.
struct FactionTuning_ {
    float brakeLookSec;                  // look-ahead time of the blocked-heading brake
    float farBendLookSec;                // look-ahead time of the bend speed limit
    float headingTimeConstantSec;        // time constant of proportional steering
    float pursuitSlotM;                  // a member pursues above this slot distance
    float pursuitLookSec;                // look-ahead time of the pursuit target
    float orcaMarginM;                   // extra gap added to unit radii in ORCA
    float squeezedGapM;                  // gap between neighbor members in narrow lanes
    float columnGapRadii;                // column spacing, in largest member radii
    float cornerCutMarginM;              // extra width kept free when corners are cut
    float lagWaitM;                      // the anchor slows down above this member lag
};

// `tuning::getForType` returns the driving parameters for the faction of `Type`, as a reference
// into a constant table that is valid for the whole run.
const FactionTuning_ &getForType(const sim::UnitType_ &Type);

}
