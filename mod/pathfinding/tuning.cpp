// This file holds the driving parameters of each faction, which `tuning::getForType` returns.
// `tuning::FactionTuning_` (tuning.h) describes each parameter.

#include <array>

#include "tuning.h"

using namespace std;

namespace {

// Rows in `sim::Faction` order, from parameter scans (docs/PARAMETERS.md, "Faction tuning").
constexpr array<tuning::FactionTuning_, static_cast<int>(sim::Faction::COUNT)> factionsTuning = {{
    // Crayven.
    {
        .brakeLookSec = 0.4f,
        .farBendLookSec = 1.6f,
        .headingTimeConstantSec = 0.05f,
        .pursuitSlotM = 4.0f,
        .pursuitLookSec = 0.8f,
        .orcaMarginM = 1.0f,
        .squeezedGapM = 3.0f,
        .columnGapRadii = 2.2f,
        .cornerCutMarginM = 8.0f,
        .lagWaitM = 16.0f,
    },
    // Order.
    {
        .brakeLookSec = 0.8f,
        .farBendLookSec = 1.2f,
        .headingTimeConstantSec = 0.1f,
        .pursuitSlotM = 8.0f,
        .pursuitLookSec = 0.8f,
        .orcaMarginM = 0.5f,
        .squeezedGapM = 3.0f,
        .columnGapRadii = 2.2f,
        .cornerCutMarginM = 8.0f,
        .lagWaitM = 8.0f,
    },
    // Phoenix.
    {
        .brakeLookSec = 0.4f,
        .farBendLookSec = 1.2f,
        .headingTimeConstantSec = 0.1f,
        .pursuitSlotM = 4.0f,
        .pursuitLookSec = 0.8f,
        .orcaMarginM = 0.5f,
        .squeezedGapM = 3.0f,
        .columnGapRadii = 2.2f,
        .cornerCutMarginM = 8.0f,
        .lagWaitM = 8.0f,
    },
}};

}        // --------------------- END namespace ---------------------


// `tuning::getForType` returns the table row for the faction of `Type`.
const tuning::FactionTuning_ &tuning::getForType(const sim::UnitType_ &Type) {
    int factionIndex = static_cast<int>(Type.faction);
    return factionsTuning[factionIndex];
}
